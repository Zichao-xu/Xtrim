#pragma once
#include "axis_kif.h"
#include <axis/auth.h>
#include <axis/aead.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <arpa/inet.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <direct.h>
#define O_CLOEXEC _O_NOINHERIT
#define lstat stat
#define fsync _commit
int win_input(const char *, int);
int win_private_dir(const char *, int);
int win_service(int (*)(void));
int win_lock(const char *, int);
int win_absolute(const char *);
#endif

#ifdef AXIS_PACKET_FLOW
int flow_stopping(void);
_Noreturn void flow_fail(void);
#define MESH_FAIL() flow_fail()
#else
#define MESH_FAIL() exit(1)
#endif
#define CHECK(x, msg)                                                                                   \
    do {                                                                                                \
        if (!(x)) {                                                                                     \
            fprintf(stderr, "AXIS Mesh: %s\n", msg);                                                    \
            MESH_FAIL();                                                                                    \
        }                                                                                               \
    } while (0)
// LIMIT bounds concurrent member relay connections (transport.h).
enum { LIMIT = 17, SLOTS = AXIS_KIF_PEERS + 1 };
typedef struct {
    uint8_t pk[AXIS_DSA_PK], kem[AXIS_MLKEM_PK_LEN];
} Public;
typedef struct { uint8_t v4[4], v6[16]; } Hints;
typedef struct {
    char key[65], ip[16];
    uint8_t admission[32];
    Hints hints;
    uint8_t alternate[60 / 4][4];
    Public auth;
} Card;
// subnet: a private IPv4 network behind this member, signed by the administrator, or "-".
typedef struct {
    char name[64], endpoint[16], role[5], subnet[19];
} MemberInfo;
typedef struct {
    uint8_t serial[32], delegate[32], until[8], bearer[AXIS_DSA_PK];
    char ip[16];
    uint8_t ct[AXIS_MLKEM_CT_LEN];
} Grant;
typedef struct {
    Grant grant;
    uint8_t proof[AXIS_DSA_SIG], device[AXIS_DSA_SIG], receipt[AXIS_DSA_SIG], claimed;
} Delegation;
// Format 7, the only signed directory (D017).
typedef struct {
    char magic[8], version[21];
    uint8_t count;
    Card nodes[SLOTS];
    uint8_t admin[AXIS_DSA_PK];
    Delegation delegation;
    MemberInfo info[SLOTS];
} Policy;
// A private IPv4 network written as its base address and prefix, inside one RFC 1918 block.
static inline int private_subnet(const char *s, uint32_t *base, uint32_t *mask) {
    char addr[16], bits[3], extra;
    struct in_addr ip;
    if (sscanf(s, "%15[0-9.]/%2[0-9]%c", addr, bits, &extra) != 2 || inet_pton(AF_INET, addr, &ip) != 1 ||
        bits[0] == '0')
        return 0;
    int n = atoi(bits);
    uint32_t a = ntohl(ip.s_addr);
    *base = a, *mask = n >= 32 ? UINT32_MAX : ~(UINT32_MAX >> n);
    return n <= 32 && (a & *mask) == a &&
           ((n >= 8 && a >> 24 == 10) || (n >= 12 && a >> 20 == 0xac1) || (n >= 16 && a >> 16 == 0xc0a8));
}
static inline int exit_member(const Policy *p, int me, const char *id) {
    for (int i = 0; id && i < p->count; i++)
        if (i != me && !strcmp(p->info[i].role, "exit") &&
            (!strcmp(id, p->nodes[i].key) || !strcmp(id, p->nodes[i].ip))) return i;
    return -1;
}
typedef struct {
    uint8_t seed[32], sk[AXIS_DSA_SK], kem[AXIS_MLKEM_SK_LEN];
    Public auth;
} SigningKey;
extern uint8_t psk[SLOTS][32], probe_key[SLOTS][32];
static inline int has_pair(int i) { return memcmp(psk[i], (uint8_t[32]){0}, 32) != 0; }
void read_exact(const char *, void *, size_t, int);
void save_exact(const char *, const void *, size_t);
void generate_key(SigningKey *);
void credentials(const char *, SigningKey *, int);
void decode(uint8_t *, const char *, size_t);
void tag(uint8_t *, int, const uint8_t *, size_t);
int valid_tag(const uint8_t *, int, const uint8_t *, size_t);
void invitation_key(uint8_t *, uint8_t *, const uint8_t *);
void randombytes(void *, size_t);
void hex(char *, const uint8_t *, size_t);
void unhex(uint8_t *, const char *);
size_t load(const char *, char *, size_t);
typedef struct {
    const char *selected, *mapping, *gateway, *member, *ice, *turn;
    int share, invitations, redeem, automatic, lease;
} Options;
extern Options options;
extern uint16_t tunnel_port;
extern char **mesh_argv;
int dns_probe(const char *, const char *, int, unsigned char[17]);
int dns_answered(int, const unsigned char[17]);
int running(void);
int usable_v4(const uint8_t raw[4]);
void gather_alternates(Card *);
void gather_hints(Hints *);
void apply_members(const Policy *, int, const Policy *, int);
int64_t millis(void);
void run_mesh(const Policy *, int, char *, const SigningKey *, const uint8_t *);
void start_tunnel(const Card *, const char *);
void routes(const Policy *, int, char *);
int routed_subnet(const Policy *, int, int);
void outer_socket(int, int);
int pair_installed(int);
void pair_roster(const Policy *, int);
int worker_running(int);
void enable_pair(int, const char *, int);
int input(const char *, int);
