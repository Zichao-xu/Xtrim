#include "mesh.h"
#include "wan.h"
#include "home.h"
#include <inttypes.h>
#include <limits.h>
#ifdef _WIN32
#include "win_files.h"
#define absolute_path win_absolute
#else
#include <sys/file.h>
#define make_directory(p) mkdir(p, 0700)
#define replace_network(p) (!rename(p, "network"))
#define absolute_path(p) (*(p) == '/')
#endif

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
    int automatic = !hub && !strcmp(ip, "auto");
    if (hub)
        addresses(ip, NULL);
    else if (!automatic)
        host(ip);
    SigningKey k;
    credentials(hub ? "hub.pq" : "node.pq", &k, 1);
    Card c = {.auth = k.auth};
    uint8_t pub[32];
    axis_node_id(pub, k.seed);
    hex(c.key, pub, 32);
    strcpy(c.ip, ip);
    if (automatic) gather_hints(&c.hints);
    Proof proof = {.auth = k.auth};
    CHECK(!axis_dsa_sign(proof.sig, &c, sizeof c, purpose(hub), k.sk) &&
              !axis_dsa_verify(proof.sig, &c, sizeof c, purpose(hub), k.auth.pk),
          "card signature failed");
    char text[sizeof proof * 2 + 1];
    hex(text, (uint8_t *)&proof, sizeof proof);
    printf("{\"key\":\"%s\",\"address\":\"%s\",\"pq\":\"%s\"", c.key, c.ip, text);
    if (automatic) {
        char hints[sizeof(Hints)*2 + 1];
        hex(hints, (uint8_t *)&c.hints, sizeof(Hints));
        printf(",\"hints\":\"%s\"", hints);
    }
    puts("}");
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
    Proof proof;
    decode((uint8_t *)&proof, value, sizeof proof);
    if (!hub && *s == ',') {
        CHECK(!c->ip[15], "invalid address");
        s = field(take(s, ",\"hints\":\""), value, sizeof value);
        decode((uint8_t *)&c->hints, value, sizeof c->hints);
    }
    s = take(s, "}");
    CHECK(!s[strspn(s, "\r\n")], "trailing card data");
    c->auth = proof.auth;
    CHECK(!axis_dsa_verify(proof.sig, c, sizeof *c, purpose(hub), c->auth.pk), "invalid card signature");
}
#include "roster.h"
#include "admin.h"
static int total(const Policy *p) { return p->count + p->hub; }
static void validate(const Policy *p) {
    CHECK((group(p) ? (!p->hub && p->count <= (directory_group(p) ? SLOTS : V6_SLOTS)) :
           (!memcmp(p->magic, "AXISPQ4", 8) && p->count <= LIMIT && p->hub <= 1)) && p->count >= (managed_group(p) ? 1 : 2) &&
              !p->version[20] && version(p->version) > 0,
          "invalid PQ membership");
    for (int i = 0; i < total(p); i++) {
        const Card *c = p->nodes + i;
        CHECK(!c->key[64] && !c->ip[managed_group(p) ? 15 : 127], "invalid card");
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
typedef uint8_t Row[V6_SLOTS][32];
static void provision(Policy *p, const SigningKey *admin) {
    static Row rows[V6_SLOTS];
    for (int i = 0; i < total(p); i++)
        for (int j = 0; j < i; j++) {
            // Independent random admission IDs survive edits and sorting.
            // Re-admission gets a new ID even with the same device keys.
            if (managed_group(p))
                axis_hmac(rows[i][j], admin->seed, 32, p->nodes[j].admission, 32, p->nodes[i].admission, 32);
            else randombytes(rows[i][j], 32);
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
    if (directory_group(p)) { pair_roster(p, me); return; }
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
            axis_kdf(psk[i], probe_key[i], NULL, row[i],
                     managed_group(p) ? (const uint8_t *)"AXIS managed pair v6" : digest,
                     managed_group(p) ? sizeof("AXIS managed pair v6") - 1 : 32);
        }
    axis_wipe(row, sizeof row);
}
#include "grant.h"
static void verify(Bundle *b) {
    CHECK(verified_signature(b),
          "invalid membership signature");
    validate(&b->p);
}
static void bundle(const char *dir, Bundle *b) {
#ifdef _WIN32
    char previous[PATH_MAX];
    int here = getcwd(previous, sizeof previous) ? 0 : -1;
#else
    int here = open(".", O_RDONLY | O_DIRECTORY);
#endif
    CHECK(here >= 0 && !chdir(dir), "cannot open network directory");
    uint8_t admin[AXIS_DSA_PK];
    read_exact("admin.pub", admin, sizeof admin, 0);
    read_bundle("members.pq", b, 0);
    CHECK(!memcmp(admin, b->p.admin, sizeof admin), "administrator mismatch");
    verify(b);
#ifdef _WIN32
    CHECK(!chdir(previous), "cannot restore working directory");
#else
    CHECK(!fchdir(here), "cannot restore working directory");
    close(here);
#endif
}
static void fingerprint(const Policy *p) {
    uint8_t digest[32];
    char text[65];
    axis_sha3(digest, p->admin, sizeof p->admin);
    hex(text, digest, sizeof digest);
    printf("Administrator SHA3-256  %s\n", text);
}
static void seal_roster(Bundle *out, SigningKey *k, const Policy *old) {
    Policy *p = &out->p;
    validate(p);
    memcpy(p->admin, k->auth.pk, sizeof p->admin);
    if (old) {
        CHECK(managed_group(old) && !memcmp(old->admin, p->admin, sizeof p->admin),
              "expected a managed roster from this administrator");
        CHECK(version(old->version) < INT64_MAX, "membership version exhausted");
        int step = directory_group(old) && !old->delegation.claimed && designated(old) >= 0 ? 2 : 1;
        CHECK(version(old->version) < INT64_MAX-step, "membership version exhausted");
        memset(p->version, 0, sizeof p->version);
        snprintf(p->version, sizeof p->version, "%" PRId64, version(old->version) + step);
    }
    if (managed_group(p))
        for (int i = 0; i < p->count; i++) {
            Card *c = &p->nodes[i];
            const Card *prior = NULL;
            for (int j = 0; old && j < old->count; j++)
                if (!strcmp(old->nodes[j].key, c->key) && !memcmp(&old->nodes[j].auth, &c->auth, sizeof c->auth))
                    prior = &old->nodes[j];
            if (prior) memcpy(c->admission, prior->admission, 32);
            else randombytes(c->admission, 32);
        }
    if (!directory_group(p)) provision(p, k);
    CHECK(!axis_dsa_sign(out->sig, encoded(out), policy_size(p), purpose_policy(p), k->sk), "cannot sign membership");
    axis_wipe(k, sizeof *k);
    verify(out);
}
static void publish(const char *path, Bundle *out) {
    Policy *p = &out->p;
    CHECK(!make_directory(path) && !chdir(path), "choose a new output directory");
    save_exact("admin.pub", p->admin, sizeof p->admin);
    save_exact("members.pq", encoded(out), policy_size(p) + sizeof out->sig);
    fingerprint(p);
    printf("Signed %d nodes with ML-DSA-44. Transfer the bundle over a trusted channel.\n", p->count);
}
static void assign_ip(char ip[16], const Policy *p);
static void sign_cards(int n, char **args) {
    static Bundle b;
    Policy *p = &b.p;
    strcpy(p->magic, "AXISPQ4");
    strcpy(p->version, "1");
    const char *hub = NULL, *map = NULL, *previous = NULL;
    for (int i = 1; i < n; i++) {
        if (!strcmp(args[i], "--previous")) {
            CHECK(++i < n && !previous, "expected one previous roster");
            previous = args[i];
        } else if (!strcmp(args[i], "--hub")) {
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
    static Bundle old;
    if (previous) bundle(previous, &old);
    if (previous && !map) {
        CHECK(!hub, "managed groups cannot include a hub");
        strcpy(p->magic, "AXISPQ6");
        int count = p->count;
        p->count = 0;
        for (int i = 0; i < count; i++) {
            Card *c = p->nodes + i;
            assign_ip(c->ip, p);
            MemberInfo *info = p->info + i;
            snprintf(info->name, sizeof info->name, "member-%.12s", c->key);
            strcpy(info->endpoint, "-");
            strcpy(info->role, "peer");
            for (int j = 0; j < old.p.count; j++)
                if (!strcmp(c->key, old.p.nodes[j].key)) {
                    strcpy(c->ip, old.p.nodes[j].ip);
                    *info = old.p.info[j];
                }
            p->count++;
        }
    } else if (map) {
        CHECK(!hub, "direct groups cannot include a hub");
        strcpy(p->magic, previous ? "AXISPQ6" : "AXISPQ5");
        read_map(p, map);
    } else CHECK(p->count <= LIMIT, "too many cards without --map");
    if (hub) {
        p->hub = 1;
        card(p->nodes + p->count, hub, 1);
    }
    if (previous && directory_group(&old.p)) strcpy(p->magic, "AXISPQ7");
    validate(p);
    SigningKey k;
    administrator(&k);
    seal_roster(&b, &k, previous ? &old.p : NULL);
    publish(args[0], &b);
}
Options options;
static int enroll, enroll_exit, observers;

static void persist(Bundle *bundle) {
    char tmp[] = ".network-XXXXXX";
#ifdef _WIN32
    int out = _mktemp_s(tmp, sizeof tmp) ? -1 : open(tmp, O_CREAT | O_EXCL | O_WRONLY, 0600);
#else
    int out = mkstemp(tmp);
#endif
    size_t size = policy_size(&bundle->p) + sizeof bundle->sig;
    CHECK(out >= 0 && write(out, encoded(bundle), size) == (ssize_t)size && !fsync(out) && !close(out) &&
              replace_network(tmp),
          "cannot persist network");
#ifndef _WIN32
    int home = open(".", O_RDONLY | O_DIRECTORY);
    CHECK(home >= 0 && !fsync(home), "cannot sync network");
    close(home);
#endif
}

static Bundle b, next;
#include "managed.h"
static const char *watched;
static int current;
static const SigningKey *signer;
#include "sync.h"
#include "admission.h"
void refresh_members(void) {
#ifdef _WIN32
    char path[PATH_MAX];
    int fd = snprintf(path, sizeof path, "%s/members.pq", watched) < PATH_MAX ? win_input(path, 0) : -1;
#else
    int dir = open(watched, O_RDONLY | O_DIRECTORY);
    int fd = dir < 0 ? -1 : openat(dir, "members.pq", O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (dir >= 0) close(dir);
#endif
    struct stat st;
    int valid = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size >= 8 && (size_t)st.st_size <= sizeof wire &&
                read(fd, &wire, st.st_size) == st.st_size && unpack(&next, &wire, st.st_size);
    if (fd >= 0) close(fd);
    apply_update(valid);
}
static void apply_update(int valid) {
    Policy *p = &next.p;
    if (!valid || !group(p) || managed_group(p) != managed_group(&b.p) || memcmp(p->admin, b.p.admin, sizeof p->admin) ||
        directory_group(p) != directory_group(&b.p) || !verified_signature(&next)) {
        puts("Ignored unsigned or foreign roster");
        return;
    }
    validate(p);
    if (version(p->version) <= version(b.p.version)) {
        puts("Ignored stale roster");
        return;
    }
    Card *self = b.p.nodes + current;
    int me = -1;
    for (int i = 0; i < p->count; i++)
        if (!strcmp(self->key, p->nodes[i].key) && !memcmp(&self->auth, &p->nodes[i].auth, sizeof self->auth))
            me = i;
    if (options.automatic) {
        redemption_reset();
        if (options.redeem && me >= 0 && pledged(p) && designated(p) == me)
            local_record("permit", p->delegation.grant.serial, 32);
    }
    persist(&next);
    CHECK(me >= 0, "membership withdrawn");
    uint8_t hash[32];
    axis_sha3(hash, encoded(&next), policy_size(p));
    unlock(p, me, signer, hash);
    if (options.automatic) {
        sync_reset();
        remap_links(&b.p, p, me);
    }
    apply_members(&b.p, current, p, me);
    if (!options.automatic) axis_wipe(psk, sizeof psk);
    b = next;
    current = me;
    printf("Applied signed roster %s\n", p->version);
}
// Local owner policy only. Neither invitation nor roster can grant these
// permissions. Explicit command-line settings keep their existing checks.
static void authorized_paths(void) {
    struct stat st;
    if (!options.mapping && !options.gateway && !options.lease && !lstat("allow-mapping", &st)) {
        static char address[16];
        char tail, seconds[11];
        Addr a = {.v4.sin_family = AF_INET};
        int fd = input("allow-mapping", 1);
        FILE *file = fd < 0 ? NULL : fdopen(fd, "r");
        CHECK(file && fscanf(file, "%15s %10[0-9] %c", address, seconds, &tail) == 2 &&
              inet_pton(AF_INET, address, ipbytes(&a)) == 1 && valid_address(&a) &&
              member_index(&b.p, address) < 0 && atoll(seconds) > 0 && atoll(seconds) <= INT32_MAX,
              "invalid local mapping authorization");
        fclose(file);
        options.mapping = "auto";
        options.gateway = address;
        options.lease = atoi(seconds);
    }
    if (!options.turn && !options.ice && !lstat("allow-turn", &st))
        options.turn = "allow-turn";
}
static void up(const char *dir, int server) {
    watched = dir;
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
    CHECK(!server || p->hub, "network has no dedicated hub");
    int pair = !group(p) && !p->hub && p->count == 2;
    options.automatic = managed_group(p) && !enroll && !options.selected && !options.nseed &&
                        !options.assist && !options.iface;
    CHECK(!directory_group(p) || enroll || options.automatic, "format 7 requires automatic paths");
    CHECK(!options.redeem || (directory_group(p) && options.automatic && !options.invitations), "redemption requires a format 7 member without invitation forwarding");
    CHECK(!options.invitations || options.automatic, "invitation relay requires a managed group");
    if (options.automatic) {
        options.tcp = options.check_udp = options.idle = 1;
        authorized_paths();
        discovery_init();
    }
    options.dynamic = options.automatic || p->hub || options.nseed || options.assist;
    CHECK(!options.via || (pair && !options.relay_only), "--via requires a two-member network");
    CHECK(options.via || (!options.subnet && !options.exit_v4), "gateway routes require --via");
    CHECK(!options.selected || group(p), "use --exit-v4 for a legacy pair");
    CHECK(!options.relay_only || ((p->hub || options.nseed) && !observers && !options.iface && !options.assist),
          "relay-only requires a relay and cannot use discovery");
    CHECK(!options.turn || options.ice || (options.automatic && !strcmp(options.turn, "allow-turn")), "--turn-file requires --ice-net");
    CHECK(!(options.member || options.share || options.tcp || options.ice) || (options.dynamic && !options.relay_only),
          "peer paths require a seed with UDP enabled");
    CHECK(!options.share || (!options.member && !options.assist), "choose one relay role");
    CHECK(options.mapping ? (options.gateway && options.lease) : (!options.gateway && !options.lease),
          "mapping requires --gateway IPv4 and --lease seconds");
    CHECK(!options.check_udp || (options.dynamic && !options.relay_only),
          "UDP diagnostics require a seed or listener and UDP enabled");
    CHECK(!options.filter_ip || (options.check_udp && (server || options.assist)),
          "--filter-ip requires --check-udp on a listener");
    CHECK(!observers || options.dynamic, "STUN requires a peer seed or hub");
    CHECK(!options.iface || p->count <= LIMIT, "LAN discovery exceeds the signed beacon capacity");
    CHECK(!(options.dynamic || options.iface) || (!options.selected && !options.subnet && !options.exit_v4),
          "dynamic exit routing requires pinned outer routes");
    if (!options.dynamic && !group(p) && !pair && !enroll)
        CHECK(options.iface, "specify a trusted LAN with --lan or a member with --seed");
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
    if (options.automatic) axis_sha3(digest, p->admin, sizeof p->admin);
    else axis_sha3(digest, encoded(&b), policy_size(p));
    if (me >= 0)
        unlock(p, me, &k, digest);
    if (dir) persist(&b);
    CHECK(me >= 0, "identity is not in this signed network");
    CHECK(!options.watch || (watched && group(p) && !options.iface && (!options.dynamic || options.automatic) && !options.selected),
          "--watch requires a direct signed map directory without exit routing");
    current = me;
    signer = &k;
    if (options.automatic) { unlink("redeemer"); unlink("ready"); unlink("confirmed"); unlink("invite-helper"); unlink(".axis-invite-helper.tmp"); }
    if (options.redeem) atexit(stop_worker);
    if (!enroll)
        run_mesh(p, server ? -1 : me, priv, &k, digest);
    axis_wipe(&k, sizeof k);
    axis_wipe(priv, sizeof priv);
}
#ifdef AXIS_PACKET_FLOW
void flow_member(const char *invitation) {
    options = (Options){0};
    signer = NULL;
    sync_reset();
    signal(SIGPIPE, SIG_IGN);
    if (access("network", F_OK)) {
        CHECK(errno == ENOENT && invitation, "invitation required");
        discovery_init();
        accept_invitation(invitation);
    }
    up(NULL, 0);
}
#else
static int mesh_main(int argc, char **argv);
#ifdef _WIN32
static char *service_args[3];
static int service_run(void) { return mesh_main(2, service_args); }
#endif
int main(int argc, char **argv) {
#ifdef _WIN32
    if (argc == 2 && !strcmp(argv[1], "/service")) { // started by the service manager: connect (D017)
        service_args[0] = argv[0], service_args[1] = "connect";
        return win_service(service_run);
    }
#endif
    return mesh_main(argc, argv);
}
static int mesh_main(int argc, char **argv) {
#ifdef _WIN32
    WSADATA w;
    CHECK(!WSAStartup(MAKEWORD(2,2), &w), "Winsock unavailable");
    _set_fmode(_O_BINARY);
#else
    umask(077);
    extern int axis_tun_main(int, char **);
    const char *base = strrchr(argv[0], '/');
    if (!strcmp(base ? base + 1 : argv[0], "axis-tun"))
        return axis_tun_main(argc, argv);
#endif
    const char *home = mesh_home();
    mesh_argv = argv;
    if (argc >= 3 && !strcmp(argv[1], "--home")) {
        static char absolute[PATH_MAX];
        if (!absolute_path(argv[2])) {
            char cwd[PATH_MAX];
            CHECK(getcwd(cwd, sizeof cwd) && snprintf(absolute, sizeof absolute, "%s/%s", cwd, argv[2]) < PATH_MAX, "invalid home");
            argv[2] = absolute;
        }
        home = argv[2];
        argc -= 2;
        argv += 2;
    }
    if (argc < 2 || !strcmp(argv[1], "--help")) {
        puts("AXIS Mesh | Post-quantum preview\n  axis-mesh [--home DIR] init PRIVATE_IP|auto\n  axis-mesh "
             "[--home "
             "DIR] sign OUTPUT CARD CARD... [--version N] [--map FILE]\n  axis-mesh verify NETWORK\n  axis-mesh enroll NETWORK");
        puts("  internet on|off (opt in to public STUN and encrypted address exchange)");
        puts("  connect --redeem (permit offline redemption) | invite-offline VALID_SECONDS");
        puts("  set-exit MEMBER_IP ENDPOINT_IPV4|off");
        puts("  invite VALID_SECONDS | accept (private invitation on stdin) | revoke MEMBER_IP");
        puts("  create [OUTPUT [ENDPOINT]] | recover VAULT [NETWORK] | sign OUTPUT --previous NETWORK [--map FILE] CARD...");
        puts("  Signing unlocks for one operation with a passphrase from stdin and locks automatically.");
        puts("  axis connect [NETWORK] [--via IPv4] [--lan DEVICE] [--seed MEMBER_IP@ADDRESS] [--assist ADDRESS]");
        puts("  --tcp | --ice-net CIDR [--turn-file ABSOLUTE_PATH] | --idle-test");
        puts("  --mapping auto|pcp|pmp|upnp --gateway IPv4 --lease SECONDS");
        puts("  --share-invites | --share-relay | --via-member MEMBER_IP | --watch (direct map, SIGHUP or Windows Ctrl+Break)");
        puts("  Optional: --relay-only or --stun IPv4:PORT, --check-udp [--filter-ip SECOND_LOCAL_IPV4]\n  axis peers [--json]");
        puts("  --exit-node ID_OR_IP or with --via: --subnet PRIVATE_CIDR or --exit-v4");
        puts("  hub-init IP[,IP] | sign OUTPUT CARD CARD... --hub HUB_CARD | hub [NETWORK]");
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
#ifdef _WIN32
    CHECK(!win_private_dir(home, 1), "use a private AXIS home");
#else
    struct stat st;
    CHECK(!mkdir(home, 0700) || errno == EEXIST, "cannot create home");
    int root = open(home, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    CHECK(root >= 0 && !fstat(root, &st) && st.st_uid == geteuid() && !(st.st_mode & 077),
          "use a private home owned by this user (0700)");
#define enter_home() fchdir(root)
#endif
    if (!strcmp(argv[1], "peers") && (argc == 2 || (argc == 3 && !strcmp(argv[2], "--json")))) {
        static Bundle b;
        CHECK(!enter_home(), "cannot enter private home");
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
    int legacy_up = !strcmp(argv[1], "up");
    int connect_cmd = legacy_up || !strcmp(argv[1], "join") || !strcmp(argv[1], "connect");
    int server = !strcmp(argv[1], "hub");
    const char *dir = NULL;
    int setting_exit = argc == 4 && !strcmp(argv[1], "set-exit");
    int withdrawing = argc == 3 && !strcmp(argv[1], "revoke");
    int offline = argc == 3 && !strcmp(argv[1], "invite-offline");
    int worker = argc == 2 && !strcmp(argv[1], "redeem-pending");
    int issuing = offline || worker || (argc == 3 && !strcmp(argv[1], "invite"));
#ifdef _WIN32
    int busy = !win_lock(home, argc == 3 && !strcmp(argv[1], "init"));
#else
    int lock = openat(root, "lock", O_CREAT | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600);
    int card_only = argc == 3 && !strcmp(argv[1], "init") &&
                    !faccessat(root, "node.pq", R_OK, 0);
    CHECK(lock >= 0, "cannot lock home");
    int busy = !card_only && flock(lock, LOCK_EX | LOCK_NB);
    if (issuing || !strcmp(argv[1], "accept")) signal(SIGPIPE, SIG_IGN);
#endif
    // Local recovery only reads the atomically published verified
    // roster. Vault creation is exclusive. Importing a roster still
    // requires sole ownership of the home.
    int local_recovery = argc == 3 && !strcmp(argv[1], "recover");
    CHECK(!busy || issuing || withdrawing || setting_exit || local_recovery, "home already in use");
    // Resolve command-line paths before entering the private state directory.
    static char paths[SLOTS + 6][PATH_MAX];
    CHECK(argc <= SLOTS + 8, "too many arguments");
    for (int i = 2; i < argc; i++) {
        if (connect_cmd && legacy_up && i == 2) {
            options.iface = argv[i];
            continue;
        }
        if ((server || connect_cmd) && !strcmp(argv[i], "--check-udp")) {
            options.check_udp = 1;
            continue;
        }
        if ((server || connect_cmd) && !strcmp(argv[i], "--filter-ip")) {
            CHECK(!options.filter_ip && ++i < argc, "expected one secondary local IPv4");
            options.filter_ip = argv[i];
            continue;
        }
        if (connect_cmd && argv[i][0] == '-') {
            const char *a = argv[i];
            if (!strcmp(a, "--watch")) { options.watch = 1; continue; }
            if (!strcmp(a, "--redeem")) { options.redeem = 1; continue; }
            if (!strcmp(a, "--share-invites")) { options.invitations = options.share = 1; continue; }
            if (!strcmp(a, "--share-relay")) { options.share = 1; continue; }
            if (!strcmp(a, "--tcp")) { options.tcp = 1; continue; }
            if (!strcmp(a, "--idle-test")) { options.idle = options.check_udp = 1; continue; }
            if (!strcmp(a, "--relay-only")) { options.relay_only = 1; continue; }
            if (!strcmp(a, "--exit-v4")) { options.exit_v4 = 1; continue; }
            CHECK(++i < argc && *argv[i] && argv[i][0] != '-', "unsupported WAN or missing connect option");
            const char *arg = argv[i];
            if (!strcmp(a, "--via") && !options.via) {
                Addr v = {0};
                v.v4.sin_family = AF_INET;
                CHECK(inet_pton(AF_INET, arg, &v.v4.sin_addr) == 1 && valid_address(&v),
                      "expected reachable IPv4 address");
                options.via = arg;
            } else if (!strcmp(a, "--lan") && !options.iface) options.iface = arg;
            else if (!strcmp(a, "--seed") && options.nseed < SLOTS) options.seeds[options.nseed++] = arg;
            else if (!strcmp(a, "--assist") && !options.assist) options.assist = arg;
            else if (!strcmp(a, "--ice-net") && !options.ice) options.ice = arg;
            else if (!strcmp(a, "--turn-file") && !options.turn && absolute_path(arg)) options.turn = arg;
            else if (!strcmp(a, "--via-member") && !options.member) options.member = arg;
            else if (!strcmp(a, "--mapping") && !options.mapping) {
                CHECK(!strcmp(arg,"pcp") || !strcmp(arg,"pmp") || !strcmp(arg,"upnp") || !strcmp(arg,"auto"),
                      "expected pcp, pmp, upnp or auto");
                options.mapping = arg;
                options.check_udp = 1;
            } else if (!strcmp(a, "--gateway") && !options.gateway) options.gateway = arg;
            else if (!strcmp(a, "--lease") && !options.lease) {
                char *end;
                long sec = strtol(arg, &end, 10);
                CHECK(!*end && sec > 0 && sec <= INT32_MAX, "invalid lease");
                options.lease = sec;
            }
            else if (!strcmp(a, "--stun")) { stun_add(arg); observers++; }
            else if (!strcmp(a, "--subnet") && !options.subnet) options.subnet = arg;
            else if (!strcmp(a, "--exit-node") && !options.selected) options.selected = arg;
            else CHECK(0, "unsupported WAN or duplicate connect option");
            continue;
        }
        if ((!strcmp(argv[1], "create") && i == 2) || !strcmp(argv[1], "recover") ||
            connect_cmd || enroll || server ||
            (!strcmp(argv[1], "sign") && strcmp(argv[i], "--version") && strcmp(argv[i], "--hub") && strcmp(argv[i], "--map") && strcmp(argv[i], "--previous") &&
             (i == 2 || strcmp(argv[i - 1], "--version")))) {
            if (!absolute_path(argv[i])) {
                char cwd[PATH_MAX];
                CHECK(getcwd(cwd, sizeof cwd) &&
                          snprintf(paths[i - 2], PATH_MAX, "%s/%s", cwd, argv[i]) < PATH_MAX,
                      "path too long");
                argv[i] = paths[i - 2];
            }
            if (connect_cmd || enroll || server) {
                CHECK(!dir, "expected one signed directory");
                dir = argv[i];
            }
        }
    }
    CHECK(!enter_home(), "cannot enter private home");
#ifndef _WIN32
    close(root);
#endif
    CHECK(access("axis.key", F_OK) < 0 && errno == ENOENT && access("admin.pub", F_OK) < 0 &&
              errno == ENOENT && access("hub-v2.key", F_OK) < 0 && errno == ENOENT &&
              access("network.db", F_OK) < 0 && errno == ENOENT,
          "use a new private home for PQ enrollment");
    if (!strcmp(argv[1], "internet") && argc == 3) {
        if (!strcmp(argv[2], "on")) {
            if (access("allow-internet", F_OK)) save_exact("allow-internet", "yes", 3);
            puts("Public STUN and encrypted address exchange enabled for this home. Providers see addresses and timing.");
        } else {
            CHECK(!strcmp(argv[2], "off"), "use internet on or internet off");
            CHECK(!unlink("allow-internet") || errno == ENOENT, "cannot remove internet consent");
            puts("Public discovery preset disabled. Explicit environment overrides still apply.");
        }
        return 0;
    }
    if (issuing || !strcmp(argv[1], "accept")) discovery_init();
    if (connect_cmd || enroll || server) {
        CHECK(!legacy_up || options.iface, "up requires a LAN adapter");
        CHECK(!enroll || dir, "enroll requires a signed directory");
        up(dir, server);
    } else if (issuing)
        invite(worker ? 0 : version(argv[2]), busy, offline, worker);
    else if (withdrawing || setting_exit)
        change_member(argv[2], busy, setting_exit ? argv[3] : NULL);
    else if (!strcmp(argv[1], "accept") && argc == 2) {
        accept_invitation(NULL); // the service or connect starts the tunnel (D017)
    } else if (!strcmp(argv[1], "create") && argc <= 4)
        create_network(argc >= 3 ? argv[2] : NULL, argc == 4 ? argv[3] : "-");
    else if (!strcmp(argv[1], "recover") && (argc == 3 || argc == 4))
        recover(argv[2], argc == 4 ? argv[3] : NULL);
    else if (!strcmp(argv[1], "init") && argc == 3) {
        issue(argv[2], 0);
    } else if (!strcmp(argv[1], "sign") && argc >= 5)
        sign_cards(argc - 2, argv + 2);
    else if (!strcmp(argv[1], "hub-init") && argc == 3)
        issue(argv[2], 1);
    else
        CHECK(0, "unsupported command or arguments; see --help");
    return 0;
}
#endif
