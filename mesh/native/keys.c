#include "wan.h"
#define MLD_CONFIG_PARAMETER_SET 44
#include "mldsa_native.h"
void invitation_key(uint8_t *pk, uint8_t *sk, const uint8_t seed[32]) {
    _Static_assert(MLDSA_SEEDBYTES == 32, "invitation seed");
    CHECK(!PQCP_MLDSA_NATIVE_MLDSA44_keypair_internal(pk, sk, seed), "cannot derive invitation key");
}
uint8_t psk[SLOTS][32], probe_key[SLOTS][32];
void randombytes(void *b, size_t n) { CHECK(!axis_randombytes(b, n), "system entropy unavailable"); }
void hex(char *out, const uint8_t *in, size_t n) {
    const char h[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        *out++ = h[in[i] >> 4];
        *out++ = h[in[i] & 15];
    }
    *out = 0;
}
void decode(uint8_t *out, const char *in, size_t n) {
    const char *h = "0123456789abcdef";
    CHECK(strlen(in) == 2 * n && strspn(in, h) == 2 * n, "invalid hexadecimal field");
    for (size_t i = 0; i < n; i++)
        out[i] = 16 * (strchr(h, in[2 * i]) - h) + (strchr(h, in[2 * i + 1]) - h);
}
void unhex(uint8_t *out, const char *in) { decode(out, in, 32); }
int input(const char *path, int secret) {
#ifdef _WIN32
    return win_input(path, secret);
#else
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    struct stat st;
    CHECK(fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode), "cannot open input file");
    CHECK(!secret || (st.st_uid == geteuid() && !(st.st_mode & 077)), "use a private key file (0600)");
    return fd;
#endif
}
void read_exact(const char *path, void *out, size_t n, int secret) {
    int fd = input(path, secret);
    uint8_t extra;
    CHECK(read(fd, out, n) == (ssize_t)n && read(fd, &extra, 1) == 0,
          "invalid file size");
    close(fd);
}
size_t load(const char *path, char *out, size_t cap) {
    int fd = input(path, 0);
    ssize_t n = read(fd, out, cap);
    close(fd);
    CHECK(n > 0 && (size_t)n < cap && !memchr(out, 0, n), "invalid card length");
    out[n] = 0;
    return n;
}
void save_exact(const char *path, const void *data, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    CHECK(fd >= 0 && write(fd, data, n) == (ssize_t)n && !fsync(fd) && !close(fd), "cannot save file");
}
void generate_key(SigningKey *k) {
    randombytes(k->seed, 32);
    CHECK(!axis_dsa_keypair(k->auth.pk, k->sk) && !axis_mlkem_keypair(k->auth.kem, k->kem),
          "key generation failed");
}
void credentials(const char *file, SigningKey *k, int create) {
    struct stat st;
    if (lstat(file, &st)) {
        CHECK(errno == ENOENT && create, "missing post-quantum identity");
        generate_key(k);
        save_exact(file, k, sizeof *k);
    } else
        read_exact(file, k, sizeof *k, 1);
}
void tag(uint8_t *out, int i, const uint8_t *msg, size_t n) {
    axis_hmac(out, probe_key[i], 32, msg, n, NULL, 0);
}
int valid_tag(const uint8_t *mac, int i, const uint8_t *msg, size_t n) {
    uint8_t expected[32];
    tag(expected, i, msg, n);
    return !axis_ct_compare(expected, mac, 32);
}
int valid_address(const Addr *a) {
    if (a->sa.sa_family == AF_INET) {
        uint32_t u = ntohl(a->v4.sin_addr.s_addr);
        return u && (u >> 24) != 127 && (u >> 16) != 0xa9fe && (u >> 28) < 14;
    }
    if (a->sa.sa_family != AF_INET6)
        return 0;
    const struct in6_addr *v = &a->v6.sin6_addr;
    return !IN6_IS_ADDR_UNSPECIFIED(v) && !IN6_IS_ADDR_LOOPBACK(v) && !IN6_IS_ADDR_MULTICAST(v) &&
           !IN6_IS_ADDR_LINKLOCAL(v) && !IN6_IS_ADDR_V4MAPPED(v);
}
