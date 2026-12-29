// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Validate the public fields locally. Only axis opens a pairing envelope.
static int random_bytes(unsigned char *b, size_t n) {
#ifdef _WIN32
    return BCryptGenRandom(NULL, b, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0;
#else
    return getentropy(b, n);
#endif
}
// O_EXCL is also honored by older Windows C runtimes.
static FILE *private_file(char *path) {
    int flags = O_WRONLY | O_CREAT | O_EXCL;
#ifdef _WIN32
    flags |= _O_BINARY;
#endif
    int fd = open(path, flags, 0600);
    if (fd < 0)
        return NULL;
    FILE *f = fdopen(fd, "wb");
    if (!f) {
        close(fd);
        remove(path);
    }
    return f;
}
static char *load_text(char *path) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END)) {
        fclose(f);
        return NULL;
    }
    long n = ftell(f);
    rewind(f);
    if (n < 0 || n > INT_MAX) {
        fclose(f);
        return NULL;
    }
    char *s = resize(NULL, n + 1);
    size_t got = fread(s, 1, n, f);
    fclose(f);
    if (got != (size_t)n || memchr(s, 0, n)) {
        free(s);
        return NULL;
    }
    s[n] = 0;
    return s;
}
static int preview(char *path) {
    char *raw = load_text(path);
    if (!raw)
        return error("cannot read profile");
    const char *visible[] = {"address",  "allowedips",          "listenport", "endpoint", "publickey",
                             "datapath", "persistentkeepalive", "lanes",      "workers",  "duplicate",
                             "table"};
    char *ctx;
    for (char *s = strtok_r(raw, "\n", &ctx); s; s = strtok_r(NULL, "\n", &ctx)) {
        s[strcspn(s, "#")] = 0;
        s = trim(s);
        if (!strcasecmp(s, "[interface]") || !strcasecmp(s, "[peer]")) {
            puts(s);
            continue;
        }
        char *v = strchr(s, '=');
        if (!v)
            continue;
        *v++ = 0;
        s = trim(s);
        v = trim(v);
        if (!strcasecmp(s, "privatekey") || !strcasecmp(s, "pqidentity") || !strcasecmp(s, "presharedkey"))
            printf("%s = [hidden]\n", s);
        if (!strcasecmp(s, "pqpeer") && strlen(v) >= 64) {
            v[64] = 0;
            printf("PQ fingerprint = ");
            quote(v);
            puts("");
        }
        for (size_t i = 0; i < lenof(visible); i++)
            if (!strcasecmp(s, visible[i])) {
                printf("%s = ", s);
                quote(v);
                puts("");
            }
    }
    free(raw);
    return 0;
}
typedef struct {
    unsigned char ip[16];
    int family, bits;
} Prefix;
static int prefix(const char *s, Prefix *p) {
    char ip[INET6_ADDRSTRLEN];
    const char *slash = strchr(s, '/');
    if (!slash || slash - s >= (int)sizeof ip)
        return 0;
    memcpy(ip, s, slash - s);
    ip[slash - s] = 0;
    memset(p, 0, sizeof *p);
    p->family = strchr(ip, ':') ? AF_INET6 : AF_INET;
    int width = p->family == AF_INET ? 32 : 128;
    if (inet_pton(p->family, ip, p->ip) != 1 || !numeric(slash + 1, width))
        return 0;
    p->bits = atoi(slash + 1);
    for (int i = p->bits; i < width; i++)
        p->ip[i / 8] &= ~(128 >> (i % 8));
    return 1;
}
static int pubhex(const char *s, char out[65]) {
    if (strlen(s) == 64) {
        for (int i = 0; i < 64; i++)
            out[i] = tolower((unsigned char)s[i]);
        out[64] = 0;
        return hexstr(out);
    }
    if (strlen(s) != 44 || s[43] != '=')
        return 0;
    const char *alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned bits = 0, acc = 0;
    int j = 0;
    for (int i = 0; i < 43; i++) {
        const char *p = strchr(alphabet, s[i]);
        if (!p)
            return 0;
        acc = acc * 64 + (unsigned)(p - alphabet);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            snprintf(out + j, 3, "%02x", (acc >> bits) & 255);
            j += 2;
        }
    }
    return j == 64;
}
static int replace_profile(char *path, char *raw, size_t begin, size_t end, char *extra) {
    unsigned char id[8];
    if (random_bytes(id, sizeof id))
        return 1;
    char *tmp = resize(NULL, strlen(path) + 32);
    snprintf(tmp, strlen(path) + 32, "%s.xtrim-", path);
    for (int i = 0; i < 8; i++)
        snprintf(tmp + strlen(tmp), 3, "%02x", id[i]);
    FILE *f = private_file(tmp);
    if (!f) {
        free(tmp);
        return error("cannot create private temporary file");
    }
    int failed =
        fwrite(raw, 1, begin, f) != begin || fputs(raw + end, f) < 0 || fputs(extra, f) < 0 || fflush(f);
#ifndef _WIN32
    if (!failed)
        failed = fsync(fileno(f));
#endif
    if (fclose(f))
        failed = 1;
#ifdef _WIN32
    if (!failed)
        failed = !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
#else
    if (!failed)
        failed = rename(tmp, path);
#endif
    if (failed)
        remove(tmp);
    free(tmp);
    if (failed)
        return error("cannot update profile");
    puts("Configuration updated. Restart the tunnel to apply changes.");
    return 0;
}
static int edit_text(char **a, int n, char *path, char *raw, char *work, int add, char *key, char *pin,
                     char *box, const Prefix *wanted) {
    size_t size = strlen(raw), start = 0, begin = size, end = size;
    int seen = 0, count = 0;
    char *next;
    for (char *line = work; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        line[strcspn(line, "#")] = 0;
        char *s = trim(line);
        if (!*s)
            continue;
        if (!seen) {
            if (strcasecmp(s, "[Interface]"))
                return bad();
            seen = 1;
            continue;
        }
        if (!strcasecmp(s, "[Peer]")) {
            start = line - work;
            if (begin < size && end == size)
                end = start;
            count++;
            continue;
        }
        char *v = strchr(s, '=');
        if (!v || *s == '[')
            return bad();
        *v++ = 0;
        v = trim(v);
        s = trim(s);
        if (!strcasecmp(s, "PublicKey")) {
            char pub[65];
            if (!count || !pubhex(v, pub))
                return bad();
            if (eq(pub, key)) {
                if (begin < size)
                    return error("ambiguous peer");
                begin = start;
            }
        }
        if (add && !strcasecmp(s, "AllowedIPs")) {
            char *ctx;
            for (char *p = strtok_r(v, " ,\t", &ctx); p; p = strtok_r(NULL, " ,\t", &ctx)) {
                Prefix other;
                if (prefix(p, &other) && !memcmp(&other, wanted, sizeof other))
                    return error("prefix already assigned");
            }
        }
    }
    if (!seen)
        return bad();
    if (!add) {
        if (begin == size)
            return error("peer not found");
        return replace_profile(path, raw, begin, end, "");
    }
    if (begin < size || count >= 16)
        return error("duplicate peer or profile limit reached");
    size_t cap = strlen(box) + strlen(a[4]) + strlen(key) + 512;
    char *extra = resize(NULL, cap);
    snprintf(extra, cap, "\n[Peer]\nPublicKey = %s\nPQPeer = %s%s\nAllowedIPs = %s\n%s%s%s", key, pin, box,
             a[4], n == 6 ? "Endpoint = " : "", n == 6 ? a[5] : "", n == 6 ? "\n" : "");
    int rc = replace_profile(path, raw, size, size, extra);
    free(extra);
    return rc;
}
static int edit_peer(int n, char **a) {
    int add = n && eq(a[0], "add");
    if (!(add && (n == 5 || n == 6)) && !(n == 3 && eq(a[0], "remove")))
        return bad();
    char *path = a[1], key[65], response[65536], *pin = NULL, *box = NULL;
#ifdef _WIN32
    DWORD flags = GetFileAttributesA(path);
    if (flags == INVALID_FILE_ATTRIBUTES ||
        (flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
        return bad();
#else
    struct stat st;
    if (lstat(path, &st) || !S_ISREG(st.st_mode))
        return bad();
#endif
    Prefix wanted;
    if (add) {
        char host[256], port[6];
        if (!prefix(a[4], &wanted) || (n == 6 && !endpoint(a[5], host, port)))
            return bad();
        if (child(args(self, "axis", "pq-import", path, a[2], a[3]), response, sizeof response, 0, -1))
            return error("pairing rejected");
        char *ctx, *pub = strtok_r(response, " \r\n", &ctx);
        pin = strtok_r(NULL, " \r\n", &ctx);
        box = strtok_r(NULL, " \r\n", &ctx);
        if (!pub || !pubhex(pub, key) || !pin || strlen(pin) != 64 || !hexstr(pin) || !box ||
            !hexstr(box) || strlen(box) % 2 || strtok_r(NULL, " \r\n", &ctx))
            return error("invalid pairing response");
    } else if (!pubhex(a[2], key))
        return bad();
    char *raw = load_text(path);
    if (!raw)
        return error("cannot read profile");
    char *work = copy(raw);
    int rc = edit_text(a, n, path, raw, work, add, key, pin, box, &wanted);
    free(work);
    free(raw);
    return rc;
}
static int profile(char *cmd, int n, char **v) {
    if (eq(cmd, "peer"))
        return edit_peer(n, v);
    if (eq(cmd, "config") && n == 2 && eq(v[0], "edit")) {
        char *ed = getenv("EDITOR"), file[4096];
#ifdef _WIN32
        if (!ed || !*ed)
            ed = "notepad.exe";
        if (!_fullpath(file, v[1], sizeof file))
            return bad();
#else
        if (!ed || !*ed)
            ed = "vi";
        if (!realpath(v[1], file))
            return error("profile not found");
#endif
        return foreground(args(ed, file));
    }
    if ((eq(cmd, "pair") && n == 3) ||
        (n == 1 && (eq(cmd, "init") || eq(cmd, "genkey") || eq(cmd, "pubkey") || eq(cmd, "fingerprint")))) {
        if (n == 1)
            return foreground(args(self, "axis", cmd, v[0]));
        return foreground(args(self, "axis", cmd, v[0], v[1], v[2]));
    }
    if (n == 1 && eq(cmd, "config"))
        return preview(*v);
    if (n == 1 && eq(cmd, "genpsk")) {
        unsigned char b[32];
        if (random_bytes(b, sizeof b))
            return 1;
        FILE *f = private_file(*v);
        if (!f)
            return error("cannot create key file");
        for (size_t i = 0; i < sizeof b; i++)
            fprintf(f, "%02x", b[i]);
        fputc('\n', f);
        int failed = ferror(f);
        return fclose(f) || failed;
    }
    return bad();
}
