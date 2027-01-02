// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#include "mesh.h"
#include "record.h"
#include "service_cache.h"
#include "home.h"
#include <inttypes.h>
#include <limits.h>
#ifdef _WIN32
#include "win_files.h"
#define absolute_path win_absolute
#else
#include <sys/file.h>
#define make_directory(p) mkdir(p, 0700)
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
typedef struct {
    Policy p;
    uint8_t sig[AXIS_DSA_SIG];
} Bundle;
#include "roster.h"
#include "admin.h"
static void validate(const Policy *p) {
    CHECK(!memcmp(p->magic, "AXISPQ7", 8) && p->count >= 1 && p->count <= SLOTS && !p->version[20] &&
              version(p->version) > 0,
          "invalid PQ membership");
    for (int i = 0; i < p->count; i++) {
        const Card *c = p->nodes + i;
        CHECK(!c->key[64] && !c->ip[15], "invalid card");
        uint8_t k[32];
        unhex(k, c->key);
        CHECK(memcmp(k, (uint8_t[32]){0}, 32), "invalid node ID");
        host(c->ip);
        for (int j = 0; j < i; j++) {
            const Card *other = p->nodes + j;
            CHECK(strcmp(c->key, other->key) && strcmp(c->ip, other->ip) &&
                      memcmp(c->auth.pk, other->auth.pk, AXIS_DSA_PK) &&
                      memcmp(c->auth.kem, other->auth.kem, AXIS_MLKEM_PK_LEN),
                  "duplicate address or key");
        }
    }
    for (int i = 0; i < p->count; i++) check_info(p, i);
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
        CHECK(!memcmp(old->admin, p->admin, sizeof p->admin), "expected a roster from this administrator");
        CHECK(version(old->version) < INT64_MAX, "membership version exhausted");
        int step = !old->delegation.claimed && designated(old) >= 0 ? 2 : 1;
        CHECK(version(old->version) < INT64_MAX-step, "membership version exhausted");
        memset(p->version, 0, sizeof p->version);
        snprintf(p->version, sizeof p->version, "%" PRId64, version(old->version) + step);
    }
    for (int i = 0; i < p->count; i++) {
        Card *c = &p->nodes[i];
        const Card *prior = NULL;
        for (int j = 0; old && j < old->count; j++)
            if (!strcmp(old->nodes[j].key, c->key) && !memcmp(&old->nodes[j].auth, &c->auth, sizeof c->auth))
                prior = &old->nodes[j];
        if (prior) memcpy(c->admission, prior->admission, 32);
        else randombytes(c->admission, 32);
    }
    CHECK(!axis_dsa_sign(out->sig, encoded(out), policy_size(p), DIRECTORY, k->sk), "cannot sign membership");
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
Options options;

static void local_record(const char *name, const void *data, size_t size) {
    CHECK(record_write(name, data, size, 1), "cannot persist local record");
#ifndef _WIN32
    int home = open(".", O_RDONLY | O_DIRECTORY);
    CHECK(home >= 0 && !fsync(home), "cannot sync local record");
    close(home);
#endif
}

static void persist(Bundle *bundle) {
    local_record("network", encoded(bundle), policy_size(&bundle->p) + sizeof bundle->sig);
}

static Bundle b, next;
#include "managed.h"
static int current;
static const SigningKey *signer;
#include "sync.h"
#include "admission.h"
static void apply_update(int valid) {
    Policy *p = &next.p;
    if (!valid || memcmp(p->admin, b.p.admin, sizeof p->admin) || !verified_signature(&next)) {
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
    pair_roster(p, me);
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
// Public discovery is on by default (D017); `internet off` disables the presets.
static void discover(int wait) {
    int presets = access("no-internet", F_OK) != 0;
    discovery_init(0, presets);
    services_open();
    if (wait) discovery_init(1, presets);
}
static const char *exit_choice(void) {
    static char chosen[80];
    struct stat st;
    if (*chosen || lstat("exit-node", &st)) return chosen;
    load("exit-node", chosen, sizeof chosen);
    chosen[strcspn(chosen, "\r\n")] = 0;
    return chosen;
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
    if (*exit_choice()) options.selected = exit_choice();
}
// A control request binds both a network and a signed member. Verify them
// against the same snapshot that will be used to connect or save the choice.
static const char *expected_network, *expected_exit;
static int local_member(SigningKey *k, uint8_t *digest) {
    Policy *p = &b.p;
    read_bundle("network", &b, 1);
    verify(&b);
    axis_sha3(digest, p->admin, sizeof p->admin);
    if (expected_network) {
        char name[65];
        hex(name, digest, 32);
        CHECK(!strcmp(name, expected_network), "the selected network changed");
    }
    credentials("node.pq", k, 0);
    uint8_t raw[32];
    char pub[65];
    axis_node_id(raw, k->seed);
    hex(pub, raw, 32);
    for (int i = 0; i < p->count; i++)
        if (!strcmp(pub, p->nodes[i].key) && !memcmp(&k->auth, &p->nodes[i].auth, sizeof k->auth)) return i;
    net_fail("identity is not in this signed network");
}
// The owner's exit choice for this device. Only a signed exit can be chosen; a roster cannot set it.
static void choose_exit(const char *id) {
    int me = -1;
    if (expected_network) {
        SigningKey k;
        uint8_t digest[32];
        me = local_member(&k, digest);
        axis_wipe(&k, sizeof k);
    }
    if (!strcmp(id, "off")) {
        CHECK(!unlink("exit-node") || errno == ENOENT, "cannot clear the exit");
        puts("No exit. Restart the connection to apply.");
        return;
    }
    if (me < 0) {
        read_bundle("network", &b, 1);
        verify(&b);
    }
    CHECK(exit_member(&b.p, me, id) >= 0, "choose a signed exit from xtrim peers");
    local_record("exit-node", id, strlen(id));
    puts("Exit chosen. Restart the connection to apply; IPv4 and DNS then go through it.");
}
static void up(void) {
    Policy *p = &b.p;
    SigningKey k;
    uint8_t digest[32];
    int me = local_member(&k, digest);
    options.automatic = 1;
    CHECK(!options.redeem || !options.invitations, "redemption requires a member without invitation forwarding");
    authorized_paths();
    int target = exit_member(p, me, options.selected);
    CHECK(!options.selected || target >= 0, "select another signed exit with xtrim peers");
    if (expected_exit) {
        const char *id = target < 0 ? "off" : p->nodes[target].key;
        CHECK(!strcmp(expected_exit, id), "the selected exit changed");
        // A saved IP may be reassigned during a roster update. Pin the member.
        if (target >= 0) options.selected = expected_exit;
    }
#ifdef _WIN32
    // Resolve discovery services before restricting DNS to the tunnel.
    discover(target >= 0);
#else
    discover(0);
#endif
    CHECK(!options.turn || options.ice || !strcmp(options.turn, "allow-turn"), "--turn-file requires --ice-net");
    CHECK(!options.share || !options.member, "choose one relay role");
    CHECK(options.mapping ? (options.gateway && options.lease) : (!options.gateway && !options.lease),
          "mapping requires --gateway IPv4 and --lease seconds");
    char priv[65];
    hex(priv, k.seed, 32);
    pair_roster(p, me);
    current = me;
    signer = &k;
    unlink("redeemer"); unlink("ready"); unlink("confirmed"); unlink("invite-helper"); unlink(".xtrim-invite-helper.tmp");
    if (options.redeem) atexit(stop_worker);
    run_mesh(p, me, priv, &k, digest);
    axis_wipe(&k, sizeof k);
    axis_wipe(priv, sizeof priv);
}
#ifdef AXIS_PACKET_FLOW
void flow_member(const char *invitation, const uint8_t *founder) {
    options = (Options){0};
    signer = NULL;
    sync_reset();
    signal(SIGPIPE, SIG_IGN);
    if (access("network", F_OK)) {
        CHECK(errno == ENOENT && (invitation || founder), "invitation required");
        b = (Bundle){0};
        if (invitation) {
            discover(1);
            accept_invitation(invitation);
        } else {
            host_key = founder;
            create_network(NULL, "-");
            host_key = NULL;
        }
    }
    up();
}
// The administrator's side of admission, beside a connected engine that owns the
// home. As on a computer, the two meet in the home alone. See mesh/ios/README.md.
void flow_admit(const uint8_t *key, int seconds) {
    signal(SIGPIPE, SIG_IGN);
    host_key = key;
    discover(1);
    invite(seconds, 1, 0, 0);
}
void flow_admit_close(void) {
    host_key = NULL;
    signal_stop();
    stop_listening(-1);
}
#else
// Called by the xtrim client with its whole command line: xtrim mesh ...
#ifdef __APPLE__
// Each control connection has its own process. Keep the existing home lock
// and teardown handlers in that process, including during client shutdown.
const MeshHost *mesh_host;
int mesh_control(char *program, const MeshHost *host, const char *network, const char *choice) {
    expected_network = network;
    mesh_host = host;
    expected_exit = choice;
    char *args[] = {program, "mesh", host ? "connect" : "exit", host ? NULL : (char *)choice, NULL};
    return mesh_main(host ? 3 : 4, args);
}
#endif
#ifdef _WIN32
static char *service_args[4];
static int service_run(void) { return mesh_main(3, service_args); }
#endif
int mesh_main(int argc, char **argv) {
#ifdef _WIN32
    if (argc == 2 && !strcmp(argv[1], "/service")) { // started by the service manager: connect (D017)
        service_args[0] = argv[0], service_args[1] = "mesh", service_args[2] = "connect";
        return win_service(service_run);
    }
    WSADATA w;
    CHECK(!WSAStartup(MAKEWORD(2,2), &w), "Winsock unavailable");
    _set_fmode(_O_BINARY);
#else
    umask(077);
#endif
    mesh_argv = argv;
    argc--, argv++;
    const char *home = mesh_home();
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
    if (argc < 2 || !strcmp(argv[1], "--help") || !strcmp(argv[1], "help")) {
        puts("Xtrim | Post-quantum preview, format 7\n  xtrim mesh [--home DIR] create [OUTPUT [ENDPOINT]] | verify NETWORK");
        puts("  invite VALID_SECONDS | accept (private invitation on stdin) | revoke MEMBER_IP");
        puts("  invite-offline VALID_SECONDS | recover VAULT [NETWORK]");
        puts("  set-exit MEMBER_IP ENDPOINT_IPV4|off | set-subnet MEMBER_IP PRIVATE_CIDR|off");
        puts("  Signing unlocks for one operation with a passphrase from stdin and locks automatically.");
        puts("  exit MEMBER_IP_OR_ID|off (this device's exit) | internet on|off (public STUN and address exchange, on by default)");
        puts("  connect [--redeem | --share-invites | --share-relay | --via-member MEMBER_IP]");
        puts("  --ice-net CIDR [--turn-file ABSOLUTE_PATH] | --stun IPv4:PORT");
        puts("  --mapping auto|pcp|pmp|upnp --gateway IPv4 --lease SECONDS\n  peers [--brief | --json]");
        return 0;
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
    CHECK(!win_private_dir(home, 1), "use a private Xtrim home");
#else
    struct stat st;
    CHECK(!mkdir(home, 0700) || errno == EEXIST, "cannot create home");
    int root = open(home, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    CHECK(root >= 0 && !fstat(root, &st) && st.st_uid == geteuid() && !(st.st_mode & 077),
          "use a private home owned by this user (0700)");
#define enter_home() fchdir(root)
#endif
    int brief = argc == 3 && !strcmp(argv[2], "--brief");
    int json = argc == 3 && !strcmp(argv[2], "--json");
    if (!strcmp(argv[1], "peers") && (argc == 2 || brief || json)) {
        static Bundle b;
        CHECK(!enter_home(), "cannot enter private home");
        read_bundle("network", &b, 1);
        verify(&b);
        SigningKey k;
        credentials("node.pq", &k, 0);
        roster(&b.p, &k, json, brief, exit_choice(), !access("admin.vault", F_OK));
        axis_wipe(&k, sizeof k);
        return 0;
    }
    int connect_cmd = argc >= 2 && !strcmp(argv[1], "connect");
    int setting = argc == 4 && (!strcmp(argv[1], "set-exit") || !strcmp(argv[1], "set-subnet"));
    int withdrawing = argc == 3 && !strcmp(argv[1], "revoke");
    int offline = argc == 3 && !strcmp(argv[1], "invite-offline");
    int worker = argc == 2 && !strcmp(argv[1], "redeem-pending");
    int issuing = offline || worker || (argc == 3 && !strcmp(argv[1], "invite"));
    int choosing = argc == 3 && !strcmp(argv[1], "exit");
#ifdef _WIN32
    int busy = !win_lock(home, 0);
#else
    int lock = openat(root, "lock", O_CREAT | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600);
    CHECK(lock >= 0, "cannot lock home");
    int busy = flock(lock, LOCK_EX | LOCK_NB);
    if (issuing || !strcmp(argv[1], "accept")) signal(SIGPIPE, SIG_IGN);
#endif
    // Local recovery only reads the atomically published verified
    // roster. Vault creation is exclusive. Importing a roster still
    // requires sole ownership of the home.
    int local_recovery = argc == 3 && !strcmp(argv[1], "recover");
    CHECK(!busy || issuing || withdrawing || setting || local_recovery || choosing, "home already in use");
    // Resolve command-line paths before entering the private state directory.
    static char paths[4][PATH_MAX];
    CHECK(argc <= 24, "too many arguments");
    for (int i = 2; i < argc; i++) {
        if (connect_cmd) {
            const char *a = argv[i];
            if (!strcmp(a, "--redeem")) { options.redeem = 1; continue; }
            if (!strcmp(a, "--share-invites")) { options.invitations = options.share = 1; continue; }
            if (!strcmp(a, "--share-relay")) { options.share = 1; continue; }
            CHECK(*a == '-' && ++i < argc && *argv[i] && argv[i][0] != '-', "unsupported or incomplete connect option");
            const char *arg = argv[i];
            if (!strcmp(a, "--ice-net") && !options.ice) options.ice = arg;
            else if (!strcmp(a, "--turn-file") && !options.turn && absolute_path(arg)) options.turn = arg;
            else if (!strcmp(a, "--via-member") && !options.member) options.member = arg;
            else if (!strcmp(a, "--mapping") && !options.mapping) {
                CHECK(!strcmp(arg,"pcp") || !strcmp(arg,"pmp") || !strcmp(arg,"upnp") || !strcmp(arg,"auto"),
                      "expected pcp, pmp, upnp or auto");
                options.mapping = arg;
            } else if (!strcmp(a, "--gateway") && !options.gateway) options.gateway = arg;
            else if (!strcmp(a, "--lease") && !options.lease) {
                char *end;
                long sec = strtol(arg, &end, 10);
                CHECK(!*end && sec > 0 && sec <= INT32_MAX, "invalid lease");
                options.lease = sec;
            }
            else if (!strcmp(a, "--stun")) stun_add(arg);
            else CHECK(0, "unsupported or duplicate connect option");
            continue;
        }
        if (((!strcmp(argv[1], "create") && i == 2) || !strcmp(argv[1], "recover")) && !absolute_path(argv[i])) {
            char cwd[PATH_MAX];
            CHECK(getcwd(cwd, sizeof cwd) && snprintf(paths[i - 2], PATH_MAX, "%s/%s", cwd, argv[i]) < PATH_MAX,
                  "path too long");
            argv[i] = paths[i - 2];
        }
    }
    CHECK(!enter_home(), "cannot enter private home");
#ifndef _WIN32
    close(root);
#endif
    if (!strcmp(argv[1], "internet") && argc == 3) {
        if (!strcmp(argv[2], "off")) {
            if (access("no-internet", F_OK)) save_exact("no-internet", "no", 2);
            puts("Public discovery disabled for this home. Explicit environment lists still apply.");
        } else {
            CHECK(!strcmp(argv[2], "on"), "use internet on or internet off");
            CHECK(!unlink("no-internet") || errno == ENOENT, "cannot remove the setting");
            puts("Public STUN and encrypted address exchange enabled (default). Providers see addresses and timing.");
        }
        return 0;
    }
    if (issuing || !strcmp(argv[1], "accept")) discover(1);
    if (connect_cmd)
        up();
    else if (issuing)
        invite(worker ? 0 : version(argv[2]), busy, offline, worker);
    else if (withdrawing || setting)
        change_member(argv[2], busy, setting ? argv[1] + 4 : NULL, setting ? argv[3] : NULL);
    else if (choosing)
        choose_exit(argv[2]);
    else if (!strcmp(argv[1], "accept") && argc == 2) {
        accept_invitation(NULL); // the service or connect starts the tunnel (D017)
    } else if (!strcmp(argv[1], "create") && argc <= 4)
        create_network(argc >= 3 ? argv[2] : NULL, argc == 4 ? argv[3] : "-");
    else if (!strcmp(argv[1], "recover") && (argc == 3 || argc == 4))
        recover(argv[2], argc == 4 ? argv[3] : NULL);
    else
        CHECK(0, "unsupported command or arguments; see --help");
    return 0;
}
#endif
