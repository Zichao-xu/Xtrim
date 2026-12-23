#include "update.c"
#include <assert.h>

static SecKeyRef signer;
static const char *tag, *fault;
static int launches;

static int fixture(const char *url, Buffer *b, time_t deadline) {
    assert(time(NULL) < deadline);
    if (!strcmp(fault, "offline"))
        return 1;
    if (strcmp(url, FEED)) {
        assert(strstr(url, tag));
        const char *body = !strcmp(fault, "hash") ? "corrupt" : tag;
        return !collect((char *)body, 1, strlen(body), b);
    }
    unsigned char d[32];
    char hex[65], line[256], signature[1024];
    CC_SHA256(tag, (CC_LONG)strlen(tag), d);
    for (int i = 0; i < 32; i++)
        snprintf(hex + i * 2, 3, "%02x", d[i]);
    int size = snprintf(line, sizeof line, "AXIS-engine-1 " ASSET " %s %d %d %s\n", tag,
                        strcmp(fault, "wire") ? 247 : 3, strcmp(fault, "kif") ? 247 : 2, hex);
    CFDataRef msg = CFDataCreate(NULL, (const UInt8 *)line, size);
    CFDataRef sig =
        SecKeyCreateSignature(signer, kSecKeyAlgorithmRSASignatureMessagePKCS1v15SHA256, msg, NULL);
    assert(sig);
    int n = b64_ntop(CFDataGetBytePtr(sig), CFDataGetLength(sig), signature, sizeof signature);
    CFRelease(sig);
    CFRelease(msg);
    if (!strcmp(fault, "signature"))
        signature[0] = signature[0] == 'A' ? 'B' : 'A';
    assert(n > 0 && collect(line, 1, size, b) && collect(signature, 1, n, b));
    return 0;
}
static int launch(const char *v, const void *bytes, size_t n, void *ctx) {
    (void)ctx;
    assert(strlen(v) == n && !memcmp(bytes, v, n));
    launches++;
    return !strcmp(v, "v10");
}
static void check(axis_updates *m, const char *v, const char *mode, const char *expected) {
    tag = v;
    fault = mode;
    m->fetch = fixture;
    axis_updates_check(m);
    axis_update_status s = axis_updates_status(m);
    if (strcmp(s.state, expected))
        fprintf(stderr, "expected %s got %s\n", expected, s.state);
    assert(!strcmp(s.state, expected));
}
int main(int argc, char **argv) {
    assert(argc == 2);
    char *dir = argv[1];
    assert(compare("v10", "v9.11") > 0 && compare("v9", "v9.0") == 0 && compare("v8.2.1", "v8.2") > 0);
    assert(!valid_tag("v1/..") && !valid_tag("v01") && !valid_tag("v1.2.3.4") && !valid_tag("v9."));
    axis_updates *m = axis_updates_open(dir, "v8");
    assert(m);
    axis_updates_close(m);
    int bits = 2048;
    CFNumberRef size = CFNumberCreate(NULL, kCFNumberIntType, &bits);
    const void *keys[] = {kSecAttrKeyType, kSecAttrKeySizeInBits}, *values[] = {kSecAttrKeyTypeRSA, size};
    CFDictionaryRef attributes = CFDictionaryCreate(NULL, keys, values, 2, NULL, NULL);
    signer = SecKeyCreateRandomKey(attributes, NULL);
    assert(signer);
    CFRelease(attributes);
    CFRelease(size);
    SecKeyRef pub = SecKeyCopyPublicKey(signer);
    m = open_key(dir, "v8", pub);
    assert(m);
    check(m, "v9", "offline", "offline");
    check(m, "v9", "signature", "invalid");
    check(m, "v9", "hash", "invalid");
    check(m, "v9", "wire", "incompatible");
    check(m, "v9", "kif", "incompatible");
    check(m, "v7", "", "stale");
    check(m, "v8", "", "current");
    check(m, "v9", "", "ready");
    axis_updates_close(m);
    m = open_key(dir, "v8", pub);
    assert(!axis_updates_start(m, "v8", 2, launch, NULL) && launches == 1);
    assert(!strcmp(m->status.current, "v9"));
    check(m, "v10", "", "ready");
    assert(!axis_updates_start(m, "v8", 2, launch, NULL) && launches == 3);
    axis_updates_close(m);
    m = open_key(dir, "v8", pub);
    check(m, "v10", "", "rollback");
    check(m, "v11", "", "ready");
    char path[PATH_MAX];
    filename(m, "pending", path);
    FILE *f = fopen(path, "wb");
    assert(f);
    fputs("tampered", f);
    fclose(f);
    assert(!axis_updates_start(m, "v8", 2, launch, NULL) && launches == 4 &&
           !strcmp(m->status.state, "invalid"));
    axis_updates_close(m);
    CFRelease(pub);
    CFRelease(signer);
    puts("Signed engine cache, version floor and rollback passed");
}
