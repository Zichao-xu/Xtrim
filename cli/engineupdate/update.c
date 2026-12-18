#include "update.h"
#include <Security/Security.h>
#include <CommonCrypto/CommonDigest.h>
#include <curl/curl.h>
#include <resolv.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ctype.h>
#include "pinned.h"

#define ASSET "axis-tun-darwin-arm64"
#define FEED "https://zichao-xu.github.io/AXIS/engine-darwin-arm64.txt"
#define RELEASE "https://github.com/Zichao-xu/AXIS/releases/download/"
enum { MAX_IMAGE = 16 << 20, MAX_MANIFEST = 4096 };
typedef struct {
    unsigned char *data;
    size_t len, limit;
} Buffer;
typedef struct {
    char tag[MAX_MANIFEST], hash[65];
} Record;
typedef int (*Fetch)(const char *, Buffer *, time_t);
struct axis_updates {
    pthread_mutex_t lock;
    int busy;
    char dir[PATH_MAX], base[MAX_MANIFEST], floor[MAX_MANIFEST];
    SecKeyRef key;
    Fetch fetch;
    axis_update_status status;
};
static int valid_tag(const char *s) {
    if (!s || *s != 'v' || strlen(s) >= MAX_MANIFEST)
        return 0;
    for (int i = 0; i < 3; i++) {
        s++;
        size_t n = strspn(s, "0123456789");
        if (!n || (n > 1 && *s == '0'))
            return 0;
        s += n;
        if (!*s)
            return 1;
        if (*s != '.')
            return 0;
    }
    return 0;
}
// Compare arbitrary-length decimal components without integer conversion.
static int compare(const char *a, const char *b) {
    for (int i = 0; i < 3; i++) {
        a = *a ? a + 1 : "0";
        b = *b ? b + 1 : "0";
        size_t m = strspn(a, "0123456789"), n = strspn(b, "0123456789");
        if (m != n)
            return m > n ? 1 : -1;
        int c = memcmp(a, b, n);
        if (c)
            return c;
        a += m;
        b += n;
    }
    return 0;
}
static size_t collect(char *data, size_t size, size_t count, void *ctx) {
    Buffer *b = ctx;
    if (!size || count > (b->limit - b->len) / size)
        return 0;
    size_t n = size * count;
    memcpy(b->data + b->len, data, n);
    b->len += n;
    return n;
}
static int download(const char *url, Buffer *b, time_t end) {
    long remaining = end - time(NULL);
    if (remaining <= 0)
        return 1;
    CURL *c = curl_easy_init();
    if (!c)
        return 1;
    int fail = curl_easy_setopt(c, CURLOPT_URL, url) || curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L) ||
               curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L) ||
               curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS, (long)CURLPROTO_HTTPS) ||
               curl_easy_setopt(c, CURLOPT_TIMEOUT, remaining) ||
               curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, collect) ||
               curl_easy_setopt(c, CURLOPT_WRITEDATA, b) || curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    return fail || code != 200;
}
static int verify(axis_updates *m, Buffer raw, Record *r) {
    if (!raw.len || raw.len > MAX_MANIFEST || memchr(raw.data, 0, raw.len))
        return -1;
    char line[MAX_MANIFEST + 1];
    memcpy(line, raw.data, raw.len);
    line[raw.len] = 0;
    char *lf = strchr(line, '\n');
    if (!lf)
        return -1;
    unsigned char sig[MAX_MANIFEST];
    int n = b64_pton(lf + 1, sig, sizeof sig);
    if (n <= 0)
        return -1;
    CFDataRef msg = CFDataCreate(NULL, raw.data, lf - line + 1), signature = CFDataCreate(NULL, sig, n);
    int ok = SecKeyVerifySignature(m->key, kSecKeyAlgorithmRSASignatureMessagePKCS1v15SHA256, msg,
                                   signature, NULL);
    CFRelease(msg);
    CFRelease(signature);
    if (!ok)
        return -1;
    *lf = 0;
    char *field[6], *ctx, *v = strtok_r(line, " \t", &ctx);
    for (int i = 0; i < 6; i++) {
        if (!v)
            return -1;
        field[i] = v;
        v = strtok_r(NULL, " \t", &ctx);
    }
    if (v || strcmp(field[1], ASSET) || !valid_tag(field[2]) || strlen(field[5]) != 64 ||
        strspn(field[5], "0123456789abcdef") != 64)
        return -1;
    strcpy(r->tag, field[2]);
    strcpy(r->hash, field[5]);
    return strcmp(field[0], "AXIS-engine-1") || strcmp(field[3], "247") || strcmp(field[4], "247");
}
static int matches(Buffer data, const Record *r) {
    if (!data.len || data.len > MAX_IMAGE)
        return 0;
    unsigned char hash[32];
    CC_SHA256(data.data, (CC_LONG)data.len, hash);
    char text[65];
    for (int i = 0; i < 32; i++)
        snprintf(text + 2 * i, 3, "%02x", hash[i]);
    return !strcmp(text, r->hash);
}
static void filename(axis_updates *m, const char *slot, char path[PATH_MAX]) {
    snprintf(path, PATH_MAX, "%s/engine-%s", m->dir, slot);
}
// Preserve the two base64 fields in the original JSON cache.
static int read_slot(axis_updates *m, const char *slot, Record *r, Buffer *data) {
    char path[PATH_MAX];
    filename(m, slot, path);
    FILE *f = fopen(path, "rb");
    if (!f)
        return errno == ENOENT ? 1 : -1;
    int ok = 0;
    char *text = NULL;
    size_t cap = 0;
    if (fseek(f, 0, SEEK_END))
        goto done;
    long size = ftell(f);
    if (size <= 0 || size > 2 * MAX_IMAGE)
        goto done;
    rewind(f);
    if (getline(&text, &cap, f) != size || fgetc(f) != EOF)
        goto done;
    const char start[] = "{\"Manifest\":\"", split[] = "\",\"Data\":\"";
    if (strncmp(text, start, sizeof start - 1))
        goto done;
    char *raw = text + sizeof start - 1, *body = strstr(raw, split);
    if (!body)
        goto done;
    *body = 0;
    body += sizeof split - 1;
    char *end = strchr(body, '"');
    if (!end || (strcmp(end, "\"}\n") && strcmp(end, "\"}")))
        goto done;
    *end = 0;
    unsigned char manifest[MAX_MANIFEST + 1];
    int n = b64_pton(raw, manifest, sizeof manifest);
    if (n <= 0 || verify(m, (Buffer){manifest, (size_t)n, MAX_MANIFEST}, r))
        goto done;
    n = b64_pton(body, data->data, data->limit + 1);
    if (n <= 0)
        goto done;
    data->len = n;
    ok = matches(*data, r);
done:
    free(text);
    fclose(f);
    return ok ? 0 : -1;
}
static int stage(axis_updates *m, Buffer raw, Buffer data) {
    char tmp[PATH_MAX], dst[PATH_MAX];
    filename(m, "stage.XXXXXX", tmp);
    filename(m, "pending", dst);
    if (mkdir(m->dir, 0700) && errno != EEXIST)
        return 1;
    int fd = mkstemp(tmp);
    if (fd < 0)
        return 1;
    FILE *f = fdopen(fd, "wb");
    if (!f) {
        close(fd);
        unlink(tmp);
        return 1;
    }
    char line[2 * MAX_MANIFEST];
    size_t cap = data.len * 2 + 8;
    char *body = malloc(cap);
    int failed = !body || b64_ntop(raw.data, raw.len, line, sizeof line) < 0 ||
                 b64_ntop(data.data, data.len, body, cap) < 0 ||
                 fprintf(f, "{\"Manifest\":\"%s\",\"Data\":\"%s\"}\n", line, body) < 0 || fflush(f) ||
                 fsync(fd);
    free(body);
    if (fclose(f))
        failed = 1;
    if (!failed && !rename(tmp, dst))
        return 0;
    unlink(tmp);
    return 1;
}
static SecKeyRef import_key(const unsigned char *p, size_t n) {
    CFDataRef data = CFDataCreate(NULL, p, n);
    CFArrayRef items = NULL;
    SecExternalFormat fmt = kSecFormatOpenSSL;
    SecExternalItemType kind = kSecItemTypePublicKey;
    OSStatus rc = SecItemImport(data, NULL, &fmt, &kind, 0, NULL, NULL, &items);
    CFRelease(data);
    if (rc || !items)
        return NULL;
    SecKeyRef key =
        CFArrayGetCount(items) == 1 ? (SecKeyRef)CFRetain(CFArrayGetValueAtIndex(items, 0)) : NULL;
    CFRelease(items);
    return key;
}
static axis_updates *open_key(const char *dir, const char *v, SecKeyRef key) {
    if (!key || !valid_tag(v) || !dir || !*dir || strlen(dir) > PATH_MAX - 32)
        return NULL;
    axis_updates *m = calloc(1, sizeof *m);
    if (!m)
        return NULL;
    Buffer b = {malloc(MAX_IMAGE + 1), 0, MAX_IMAGE};
    if (!b.data || pthread_mutex_init(&m->lock, NULL)) {
        free(b.data);
        free(m);
        return NULL;
    }
    m->key = (SecKeyRef)CFRetain(key);
    m->fetch = download;
    strcpy(m->dir, dir);
    strcpy(m->base, v);
    strcpy(m->floor, v);
    strcpy(m->status.current, v);
    m->status.state = "idle";
    const char *slots[] = {"current", "rejected", "pending"};
    for (int i = 0; i < 3; i++) {
        Record r;
        int rc = read_slot(m, slots[i], &r, &b);
        if (rc < 0)
            m->status.state = "invalid";
        if (rc || compare(r.tag, m->floor) <= 0)
            continue;
        strcpy(m->floor, r.tag);
        if (!i)
            strcpy(m->status.current, r.tag);
        else if (i == 1)
            m->status.state = "rollback";
        else {
            strcpy(m->status.pending, r.tag);
            m->status.state = "ready";
        }
    }
    free(b.data);
    return m;
}
axis_updates *axis_updates_open(const char *dir, const char *v) {
    SecKeyRef key = import_key(pinned, sizeof pinned);
    if (!key)
        return NULL;
    axis_updates *m = open_key(dir, v, key);
    CFRelease(key);
    return m;
}
void axis_updates_close(axis_updates *m) {
    if (m) {
        pthread_mutex_destroy(&m->lock);
        CFRelease(m->key);
        free(m);
    }
}
axis_update_status axis_updates_status(axis_updates *m) {
    pthread_mutex_lock(&m->lock);
    axis_update_status s = m->status;
    pthread_mutex_unlock(&m->lock);
    return s;
}
void axis_updates_check(axis_updates *m) {
    pthread_mutex_lock(&m->lock);
    if (m->busy) {
        pthread_mutex_unlock(&m->lock);
        return;
    }
    axis_update_status *s = &m->status;
    m->busy = 1;
    s->state = "checking";
    s->latest[0] = 0;
    pthread_mutex_unlock(&m->lock);
    unsigned char buf[MAX_MANIFEST];
    Buffer raw = {buf, 0, sizeof buf}, data = {NULL, 0, MAX_IMAGE};
    Record r = {0};
    time_t end = time(NULL) + 120;
    int rc = m->fetch(FEED, &raw, end) ? -2 : verify(m, raw, &r);
    pthread_mutex_lock(&m->lock);
    strcpy(s->latest, r.tag);
    if (rc)
        s->state = rc == -2 ? "offline" : rc < 0 ? "invalid" : "incompatible";
    else if (compare(r.tag, m->floor) <= 0)
        s->state = *s->pending                         ? "ready"
                   : compare(m->floor, s->current) > 0 ? "rollback"
                   : compare(r.tag, m->floor) < 0      ? "stale"
                                                       : "current";
    else {
        s->state = "downloading";
        pthread_mutex_unlock(&m->lock);
        char url[MAX_MANIFEST + 128];
        snprintf(url, sizeof url, RELEASE "%s/" ASSET, r.tag);
        data.data = malloc(MAX_IMAGE);
        int failed = !data.data || m->fetch(url, &data, end);
        pthread_mutex_lock(&m->lock);
        if (failed)
            s->state = "offline";
        else if (!matches(data, &r))
            s->state = "invalid";
        else if (stage(m, raw, data))
            s->state = "storage";
        else {
            strcpy(m->floor, r.tag);
            strcpy(s->pending, r.tag);
            s->state = "ready";
        }
    }
    free(data.data);
    m->busy = 0;
    pthread_mutex_unlock(&m->lock);
}
int axis_updates_start(axis_updates *m, const void *base, size_t n, axis_launch launch, void *ctx) {
    Buffer data = {malloc(MAX_IMAGE + 1), 0, MAX_IMAGE};
    if (!data.data)
        return -1;
    pthread_mutex_lock(&m->lock);
    axis_update_status *s = &m->status;
    int rc = 0;
    Record r;
    if (*s->pending) {
        int valid = !read_slot(m, "pending", &r, &data) && !strcmp(r.tag, s->pending);
        s->pending[0] = 0;
        if (valid) {
            int failed = launch(r.tag, data.data, data.len, ctx);
            char src[PATH_MAX], dst[PATH_MAX];
            filename(m, "pending", src);
            filename(m, failed ? "rejected" : "current", dst);
            s->state = rename(src, dst) ? "storage" : failed ? "rollback" : "installed";
            if (!failed) {
                strcpy(s->current, r.tag);
                goto done;
            }
        } else
            s->state = "invalid";
    }
    if (!read_slot(m, "current", &r, &data) && !strcmp(r.tag, s->current))
        rc = launch(r.tag, data.data, data.len, ctx);
    else {
        if (strcmp(s->current, m->base)) {
            s->state = "invalid";
            strcpy(s->current, m->base);
        }
        rc = launch(m->base, base, n, ctx);
    }
done:
    free(data.data);
    pthread_mutex_unlock(&m->lock);
    return rc;
}
