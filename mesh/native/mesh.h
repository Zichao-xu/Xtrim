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
enum { LIMIT = 17, LEGACY = LIMIT + 1, V6_SLOTS = 100, SLOTS = AXIS_KIF_PEERS + 1 };
typedef struct {
    uint8_t pk[AXIS_DSA_PK], kem[AXIS_MLKEM_PK_LEN];
} Public;
typedef struct { uint8_t v4[4], v6[16]; } Hints;
typedef struct {
    char key[65];
    union {
        char ip[128]; // Legacy cards include dual-stack hub addresses.
        struct { char ipv4[16]; uint8_t admission[32]; Hints hints; uint8_t alternate[60 / 4][4]; };
    };
    Public auth;
} Card;
typedef struct {
    uint8_t ct[AXIS_MLKEM_CT_LEN], encrypted[V6_SLOTS][32], tag[16];
} Box;
typedef struct {
    char name[64], endpoint[16], role[5];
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
typedef struct {
    char magic[8], version[21];
    uint8_t count, hub;
    Card nodes[SLOTS];
    uint8_t admin[AXIS_DSA_PK];
    union { Box boxes[V6_SLOTS]; Delegation delegation; };
    MemberInfo info[SLOTS];
} Policy;
static inline int exit_member(const Policy *p, int me, const char *id) {
    for (int i = 0; id && i < p->count; i++)
        if (i != me && !strcmp(p->info[i].role, "exit") &&
            (!strcmp(id, p->nodes[i].key) || !strcmp(id, p->nodes[i].ip))) return i;
    return -1;
}
static inline int directory_group(const Policy *p) { return !memcmp(p->magic, "AXISPQ7", 8); }
static inline int managed_group(const Policy *p) { return directory_group(p) || !memcmp(p->magic, "AXISPQ6", 8); }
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
void addresses(const char *, const Policy *);
void tag(uint8_t *, int, const uint8_t *, size_t);
int valid_tag(const uint8_t *, int, const uint8_t *, size_t);
void invitation_key(uint8_t *, uint8_t *, const uint8_t *);
void randombytes(void *, size_t);
void hex(char *, const uint8_t *, size_t);
void unhex(uint8_t *, const char *);
size_t load(const char *, char *, size_t);
typedef struct {
    const char *filter_ip, *via, *subnet, *selected, *iface, *assist, *seeds[SLOTS];
    const char *mapping, *gateway, *member, *ice, *turn;
    int share, invitations, redeem, tcp, watch, automatic;
    int lease, idle, check_udp, exit_v4, relay_only, nseed, dynamic;
} Options;
extern Options options;
extern uint16_t tunnel_port;
extern char **mesh_argv;
int probe_dns(const char *, const char *, int);
int running(void);
void refresh_members(void);
int usable_v4(const uint8_t raw[4]);
void gather_alternates(Card *);
void gather_hints(Hints *);
void apply_members(const Policy *, int, const Policy *, int);
int64_t millis(void);
void run_mesh(const Policy *, int, char *, const SigningKey *, const uint8_t *);
void start_tunnel(const Card *, const char *);
void routes(const Policy *, int, char *, const char *(*endpoint)(int, const char *));
int pair_installed(int);
void pair_roster(const Policy *, int);
int worker_running(int);
void enable_pair(int, const char *, int);
void install(const Card *, int, const char *, const char *);
int lan_poll(const Policy *, int, const uint8_t *, uint16_t);
void lan_receive(const Policy *, int, const uint8_t *, const uint8_t *, int);
enum { LAN_WINDOW_MS = 1500 };
int input(const char *, int);
