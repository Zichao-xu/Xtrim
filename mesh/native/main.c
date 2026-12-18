#include "mesh.h"
#include "wan.h"
#include <inttypes.h>
#include <limits.h>
#include <sys/file.h>

static int64_t version(const char *s) {
    char *end;
    errno = 0;
    long long n = strtoll(s, &end, 10);
    CHECK(!errno && !*end && n > 0 && n <= INT64_MAX, "invalid membership version");
    return n;
}
static void host(const char *s) {
    struct in_addr ip;
    CHECK(inet_pton(AF_INET, s, &ip) == 1, "invalid IPv4 address");
    unsigned h = ntohl(ip.s_addr);
    CHECK((h >> 24) == 10 || (h >> 20) == 0xac1 || (h >> 16) == 0xc0a8, "use a private IPv4 address");
}
static int compare(const void *a, const void *b) {
    return strcmp(((const Card *)a)->key, ((const Card *)b)->key);
}
#define POLICY "AXIS Mesh policy v4"
typedef struct {
    Policy p;
    uint8_t sig[AXIS_DSA_SIG];
} Bundle;
typedef struct {
    Public auth;
    uint8_t sig[AXIS_DSA_SIG];
} Proof;
static const char *purpose(int hub) { return hub ? "AXIS hub card v4" : "AXIS member card v4"; }
static void issue(const char *ip, int hub) {
    if (hub)
        addresses(ip, NULL);
    else
        host(ip);
    SigningKey k;
    credentials(hub ? "hub.pq" : "node.pq", &k, 1);
    Card c = {.auth = k.auth};
    uint8_t pub[32];
    axis_node_id(pub, k.seed);
    hex(c.key, pub, 32);
    strcpy(c.ip, ip);
    Proof proof = {.auth = k.auth};
    CHECK(!axis_dsa_sign(proof.sig, &c, sizeof c, purpose(hub), k.sk) &&
              !axis_dsa_verify(proof.sig, &c, sizeof c, purpose(hub), k.auth.pk),
          "card signature failed");
    char text[sizeof proof * 2 + 1];
    hex(text, (uint8_t *)&proof, sizeof proof);
    printf("{\"key\":\"%s\",\"address\":\"%s\",\"pq\":\"%s\"}\n", c.key, c.ip, text);
    axis_wipe(&k, sizeof k);
}
static const char *take(const char *s, const char *part) {
    size_t n = strlen(part);
    CHECK(!strncmp(s, part, n), "expected a native PQ card");
    return s + n;
}
static const char *field(const char *s, char *out, size_t cap) {
    const char *end = strchr(s, '"');
    CHECK(end && end > s && (size_t)(end - s) < cap, "invalid card field");
    memcpy(out, s, end - s);
    out[end - s] = 0;
    return end + 1;
}
static void card(Card *c, const char *path, int hub) {
    char buf[2 * sizeof(Proof) + 256], value[2 * sizeof(Proof) + 1];
    load(path, buf, sizeof buf);
    const char *s = field(take(buf, "{\"key\":\""), c->key, sizeof c->key);
    s = field(take(s, ",\"address\":\""), c->ip, sizeof c->ip);
    s = field(take(s, ",\"pq\":\""), value, sizeof value);
    s = take(s, "}");
    CHECK(!s[strspn(s, "\r\n")], "trailing card data");
    Proof proof;
    decode((uint8_t *)&proof, value, sizeof proof);
    c->auth = proof.auth;
    CHECK(!axis_dsa_verify(proof.sig, c, sizeof *c, purpose(hub), c->auth.pk), "invalid card signature");
}
#include "roster.h"
static int total(const Policy *p) { return p->count + p->hub; }
static void validate(const Policy *p) {
    CHECK((group(p) ? (!p->hub && p->count <= SLOTS) :
           (!memcmp(p->magic, "AXISPQ4", 8) && p->count <= LIMIT && p->hub <= 1)) && p->count >= 2 &&
              !p->version[20] && version(p->version) > 0,
          "invalid PQ membership");
    for (int i = 0; i < total(p); i++) {
        const Card *c = p->nodes + i;
        CHECK(!c->key[64] && !c->ip[127], "invalid card");
        uint8_t k[32];
        unhex(k, c->key);
        CHECK(memcmp(k, (uint8_t[32]){0}, 32), "invalid AXIS node ID");
        if (i == p->count) {
            addresses(c->ip, p);
            memcpy(hub_public, k, 32);
        } else
            host(c->ip);
        for (int j = 0; j < i; j++) {
            const Card *other = p->nodes + j;
            CHECK(strcmp(c->key, other->key) && strcmp(c->ip, other->ip) &&
                      memcmp(c->auth.pk, other->auth.pk, AXIS_DSA_PK) &&
                      memcmp(c->auth.kem, other->auth.kem, AXIS_MLKEM_PK_LEN),
                  "duplicate address or key");
        }
    }
    if (group(p))
        for (int i = 0; i < p->count; i++) check_info(p, i);
}
// Each recipient gets an independently encapsulated AES key used exactly
// once. The signature covers every box and the complete recipient roster.
typedef uint8_t Row[SLOTS][32];
static void provision(Policy *p) {
    static Row rows[SLOTS];
    for (int i = 0; i < total(p); i++)
        for (int j = 0; j < i; j++) {
            randombytes(rows[i][j], 32);
            memcpy(rows[j][i], rows[i][j], 32);
        }
    for (int i = 0; i < total(p); i++) {
        Box *b = p->boxes + i;
        uint8_t secret[32];
        axis_aead a;
        CHECK(!axis_mlkem_encaps(b->ct, secret, p->nodes[i].auth.kem) && !axis_aead_init(&a, secret),
              "cannot wrap peer keys");
        axis_aead_seal(&a, 0, (const uint8_t *)p->nodes[i].key, 64, (uint8_t *)b->encrypted,
                       (uint8_t *)rows[i], row_bytes(p), b->tag);
        axis_aead_wipe(&a);
        axis_wipe(secret, 32);
    }
    axis_wipe(rows, sizeof rows);
}
static void unlock(const Policy *p, int me, const SigningKey *k, const uint8_t digest[32]) {
    const Box *b = p->boxes + me;
    uint8_t secret[32];
    axis_aead a;
    Row row;
    CHECK(!axis_mlkem_decaps(secret, b->ct, k->kem) && !axis_aead_init(&a, secret) &&
              !axis_aead_open(&a, 0, (const uint8_t *)p->nodes[me].key, 64, (uint8_t *)row,
                              (const uint8_t *)b->encrypted, row_bytes(p), b->tag),
          "cannot open signed peer keys");
    axis_aead_wipe(&a);
    axis_wipe(secret, 32);
    for (int i = 0; i < total(p); i++)
        if (i != me) {
            CHECK(axis_ct_compare(row[i], (uint8_t[32]){0}, 32), "missing peer secret");
            axis_kdf(psk[i], probe_key[i], NULL, row[i], digest, 32);
        }
    axis_wipe(row, sizeof row);
}
static void verify(Bundle *b) {
    CHECK(!axis_dsa_verify(b->sig, encoded(b), policy_size(&b->p), purpose_policy(&b->p), b->p.admin),
          "invalid membership signature");
    validate(&b->p);
}
static void bundle(const char *dir, Bundle *b) {
    int here = open(".", O_RDONLY | O_DIRECTORY);
    CHECK(here >= 0 && !chdir(dir), "cannot open network directory");
    uint8_t admin[AXIS_DSA_PK];
    read_exact("admin.pub", admin, sizeof admin, 0);
    read_bundle("members.pq", b, 0);
    CHECK(!memcmp(admin, b->p.admin, sizeof admin), "administrator mismatch");
    verify(b);
    CHECK(!fchdir(here), "cannot restore working directory");
    close(here);
}
static void fingerprint(const Policy *p) {
    uint8_t digest[32];
    char text[65];
    axis_sha3(digest, p->admin, sizeof p->admin);
    hex(text, digest, sizeof digest);
    printf("Administrator SHA3-256  %s\n", text);
}
static void sign_cards(int n, char **args) {
    static Bundle b;
    Policy *p = &b.p;
    strcpy(p->magic, "AXISPQ4");
    strcpy(p->version, "1");
    const char *hub = NULL, *map = NULL;
    for (int i = 1; i < n; i++) {
        if (!strcmp(args[i], "--hub")) {
            CHECK(++i < n && !hub, "expected one hub card");
            hub = args[i];
        } else if (!strcmp(args[i], "--map")) {
            CHECK(++i < n && !map, "expected a direct map");
            map = args[i];
        } else if (!strcmp(args[i], "--version")) {
            CHECK(++i < n, "missing version");
            snprintf(p->version, sizeof p->version, "%" PRId64, version(args[i]));
        } else {
            CHECK(p->count < SLOTS, "too many cards");
            card(p->nodes + p->count++, args[i], 0);
        }
    }
    qsort(p->nodes, p->count, sizeof(Card), compare);
    if (map) {
        CHECK(!hub, "direct groups cannot include a hub");
        strcpy(p->magic, "AXISPQ5");
        read_map(p, map);
    } else CHECK(p->count <= LIMIT, "too many cards without --map");
    if (hub) {
        p->hub = 1;
        card(p->nodes + p->count, hub, 1);
    }
    validate(p);
    SigningKey k;
    credentials("admin.pq", &k, 1);
    memcpy(p->admin, k.auth.pk, sizeof p->admin);
    provision(p);
    CHECK(!axis_dsa_sign(b.sig, encoded(&b), policy_size(p), purpose_policy(p), k.sk), "cannot sign membership");
    axis_wipe(&k, sizeof k);
    verify(&b);
    CHECK(!mkdir(args[0], 0700) && !chdir(args[0]), "choose a new output directory");
    save_exact("admin.pub", p->admin, sizeof p->admin);
    save_exact("members.pq", encoded(&b), policy_size(p) + sizeof b.sig);
    fingerprint(p);
    printf("Signed %d nodes with ML-DSA-44. Transfer the bundle over a trusted channel.\n", p->count);
}
static const char *via, *subnet, *selected;
static int direct, enroll, enroll_exit, exit_v4;

static void up(const char *device, const char *dir, int server, int relay_only) {
    static Bundle b, next;
    Policy *p = &b.p;
    struct stat st;
    int saved = !lstat("network", &st);
    if (saved) {
        read_bundle("network", &b, 1);
        verify(&b);
    } else
        CHECK(errno == ENOENT && dir, "first start requires a trusted network directory");
    if (saved && getenv("AXIS_MESH_RECONNECT")) dir = NULL;
    if (dir) {
        bundle(dir, &next);
        if (saved) {
            CHECK(!memcmp(next.p.admin, p->admin, sizeof p->admin), "administrator changed");
            CHECK(version(next.p.version) > version(p->version) || !memcmp(&b, &next, sizeof b),
                  "stale or conflicting membership");
        }
        b = next;
    }
    CHECK((device == NULL) == p->hub, "use up for LAN and join or hub for WAN");
    CHECK(!group(p) || direct, "use connect for direct groups");
    if (direct)
        CHECK(group(p) || (p->count == 2 && !p->hub), "connect requires a pair or a signed direct map");
    SigningKey k;
    credentials(server ? "hub.pq" : "node.pq", &k, 0);
    char priv[65], pub[65];
    uint8_t raw[32], digest[32];
    axis_node_id(raw, k.seed);
    hex(priv, k.seed, 32);
    hex(pub, raw, 32);
    int me = -1;
    for (int i = 0; i < total(p); i++)
        if ((i == p->count) == server && !strcmp(pub, p->nodes[i].key) &&
            !memcmp(&k.auth, &p->nodes[i].auth, sizeof k.auth))
            me = i;
    CHECK(me >= 0 || (!server && saved), "identity is not in this signed network");
    if (enroll_exit)
        CHECK(group(p) && me >= 0 && !strcmp(p->info[me].role, "exit"), "local member is not a signed exit");
    axis_sha3(digest, encoded(&b), policy_size(p));
    if (me >= 0)
        unlock(p, me, &k, digest);
    if (dir) {
        char tmp[] = ".network-XXXXXX";
        int out = mkstemp(tmp);
        size_t size = policy_size(p) + sizeof b.sig;
        CHECK(out >= 0 && write(out, encoded(&b), size) == (ssize_t)size && !fsync(out) && !close(out) &&
                  !rename(tmp, "network"),
              "cannot persist network");
        int home = open(".", O_RDONLY | O_DIRECTORY);
        CHECK(home >= 0 && !fsync(home), "cannot sync network");
        close(home);
    }
    CHECK(me >= 0, "identity is not in this signed network");
    if (direct) {
        axis_wipe(&k, sizeof k);
        if (!enroll && group(p)) {
            CHECK(!via && !subnet && !exit_v4, "use --exit-node with a signed direct map");
            connect_group(p, me, priv, selected);
        } else if (!enroll) {
            CHECK(!selected, "use --exit-v4 for a legacy pair");
            connect_pair(p, me, priv, via, subnet, exit_v4);
        }
        return;
    }
#ifdef __linux__
    if (server)
        memcpy(hub_private, k.seed, 32);
    if (!device)
        wan(p, server ? -1 : me, priv, &k, digest, relay_only);
    else
        serve(p, me, device, priv, &k, digest);
#else
    CHECK(0, "use connect on macOS");
#endif
}
int main(int argc, char **argv) {
    const char *home = "/var/lib/axis-mesh-pq";
    umask(077);
    extern int axis_tun_main(int, char **);
    const char *base = strrchr(argv[0], '/');
    if (!strcmp(base ? base + 1 : argv[0], "axis-tun"))
        return axis_tun_main(argc, argv);
    mesh_argv = argv;
    if (argc >= 3 && !strcmp(argv[1], "--home")) {
        static char absolute[PATH_MAX];
        if (argv[2][0] != '/') {
            char cwd[PATH_MAX];
            CHECK(getcwd(cwd, sizeof cwd) && snprintf(absolute, sizeof absolute, "%s/%s", cwd, argv[2]) < PATH_MAX, "invalid home");
            argv[2] = absolute;
        }
        home = argv[2];
        argc -= 2;
        argv += 2;
    }
    if (argc < 2 || !strcmp(argv[1], "--help")) {
        puts("AXIS Mesh | Post-quantum preview\n  axis-mesh [--home DIR] init PRIVATE_IP\n  axis-mesh "
             "[--home "
             "DIR] sign OUTPUT CARD CARD... [--version N] [--map FILE]\n  axis-mesh verify NETWORK\n  axis-mesh enroll NETWORK");
        puts("  axis connect [NETWORK] [--via IPv4]\n  axis peers [--json]");
#ifdef __APPLE__
        puts("  Direct group: axis connect [--exit-node ID_OR_IP]");
        puts("  With --via add [--subnet PRIVATE_CIDR] [--exit-v4] (IPv6 stays local)");
#else
        puts("  axis-mesh [--home DIR] up DEVICE [NETWORK]");
        puts("  hub-init IP[,IP] | sign OUTPUT CARD CARD... --hub HUB_CARD | hub [NETWORK] | join "
             "[NETWORK] "
             "[--relay-only | --stun IPv4:PORT ...]");
#endif
        return argc < 2 ? 2 : 0;
    }
    if (!strcmp(argv[1], "verify") && argc == 3) {
        static Bundle b;
        bundle(argv[2], &b);
        fingerprint(&b.p);
        printf("Valid ML-DSA-44 bundle: %d nodes, version %s. Check admin.pub out of band.\n", b.p.count,
               b.p.version);
        return 0;
    }
    struct stat st;
    CHECK(!mkdir(home, 0700) || errno == EEXIST, "cannot create home");
    int root = open(home, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    CHECK(root >= 0 && !fstat(root, &st) && st.st_uid == geteuid() && !(st.st_mode & 077),
          "use a private home owned by this user (0700)");
    if (!strcmp(argv[1], "peers") && (argc == 2 || (argc == 3 && !strcmp(argv[2], "--json")))) {
        static Bundle b;
        CHECK(!fchdir(root), "cannot enter private home");
        read_bundle("network", &b, 1);
        verify(&b);
        SigningKey k;
        credentials("node.pq", &k, 0);
        roster(&b.p, &k, argc == 3);
        axis_wipe(&k, sizeof k);
        return 0;
    }
    enroll_exit = !strcmp(argv[1], "enroll-exit");
    enroll = enroll_exit || !strcmp(argv[1], "enroll");
    direct = enroll || !strcmp(argv[1], "connect");
#ifdef __APPLE__
    CHECK(direct || !strcmp(argv[1], "init") || !strcmp(argv[1], "sign"), "use connect on macOS");
#endif
    int lock = openat(root, "lock", O_CREAT | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600);
    CHECK(lock >= 0 && !flock(lock, LOCK_EX | LOCK_NB), "home already in use");
    // Resolve command-line paths before entering the private state directory.
    static char paths[SLOTS + 6][PATH_MAX];
    int observers = 0;
    CHECK(argc <= SLOTS + 8, "too many arguments");
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[1], "join") && !strcmp(argv[i], "--stun")) {
            CHECK(++i < argc, "missing STUN observer");
#ifdef __linux__
            stun_add(argv[i]);
#endif
            observers++;
            continue;
        }
        if ((!strcmp(argv[1], "join") || !strcmp(argv[1], "hub")) && !strncmp(argv[i], "--", 2))
            CHECK(!strcmp(argv[1], "join") && !strcmp(argv[i], "--relay-only"),
                  "unsupported WAN option");
        if (((!strcmp(argv[1], "join") || !strcmp(argv[1], "hub")) && strcmp(argv[i], "--relay-only")) ||
            (direct && i == 2 && argv[i][0] != '-') ||
            (!strcmp(argv[1], "up") && i == 3) ||
            (!strcmp(argv[1], "sign") && strcmp(argv[i], "--version") && strcmp(argv[i], "--hub") && strcmp(argv[i], "--map") &&
             (i == 2 || strcmp(argv[i - 1], "--version")))) {
            if (argv[i][0] != '/') {
                char cwd[PATH_MAX];
                CHECK(getcwd(cwd, sizeof cwd) &&
                          snprintf(paths[i - 2], PATH_MAX, "%s/%s", cwd, argv[i]) < PATH_MAX,
                      "path too long");
                argv[i] = paths[i - 2];
            }
        }
    }
    CHECK(!fchdir(root), "cannot enter private home");
    close(root);
    CHECK(access("axis.key", F_OK) < 0 && errno == ENOENT && access("admin.pub", F_OK) < 0 &&
              errno == ENOENT && access("hub-v2.key", F_OK) < 0 && errno == ENOENT &&
              access("network.db", F_OK) < 0 && errno == ENOENT,
          "use a new private home for PQ enrollment");
    if (direct) {
        const char *dir = NULL;
        for (int i = 2; i < argc; i++) {
            if (i == 2 && argv[i][0] != '-')
                dir = argv[i];
            else if (!strcmp(argv[i], "--via") && !via && i + 1 < argc) {
                via = argv[++i];
                Addr a = {0};
                a.v4.sin_family = AF_INET;
                CHECK(inet_pton(AF_INET, via, &a.v4.sin_addr) == 1 && valid_address(&a),
                      "expected reachable IPv4 address");
            }
#ifdef __APPLE__
            else if (!strcmp(argv[i], "--subnet") && !subnet && i + 1 < argc)
                subnet = argv[++i];
            else if (!strcmp(argv[i], "--exit-node") && !selected && i + 1 < argc)
                selected = argv[++i];
            else if (!strcmp(argv[i], "--exit-v4") && !exit_v4)
                exit_v4 = 1;
#endif
            else
                CHECK(0, "invalid connect arguments");
        }
        CHECK(!enroll || (argc == 3 && dir), "enroll requires a signed directory");
        CHECK(via || (!subnet && !exit_v4), "gateway routes require --via");
        up("", dir, 0, 0);
    } else if (!strcmp(argv[1], "init") && argc == 3) {
        issue(argv[2], 0);
    } else if (!strcmp(argv[1], "sign") && argc >= 5)
        sign_cards(argc - 2, argv + 2);
    else if (!strcmp(argv[1], "up") && (argc == 3 || argc == 4))
        up(argv[2], argc == 4 ? argv[3] : NULL, 0, 0);
    else if (!strcmp(argv[1], "hub-init") && argc == 3)
        issue(argv[2], 1);
    else if (!strcmp(argv[1], "hub") && argc <= 3)
        up(NULL, argc == 3 ? argv[2] : NULL, 1, 0);
    else if (!strcmp(argv[1], "join")) {
        const char *dir = NULL;
        int relay = 0;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--stun")) {
                i++;
                continue;
            }
            if (!strcmp(argv[i], "--relay-only"))
                relay = 1;
            else {
                CHECK(!dir, "unsupported join option");
                dir = argv[i];
            }
        }
        CHECK(!relay || !observers, "relay-only mode cannot use STUN");
        up(NULL, dir, 0, relay);
    } else
        CHECK(0, "unsupported command or arguments; see --help");
    return 0;
}
