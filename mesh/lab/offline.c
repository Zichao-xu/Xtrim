// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Isolated format experiment. Objects below are records, never UDP datagrams.
#include "mesh.h"
#include "axis/handshake.h"
#include <assert.h>
#include <sys/wait.h>
#ifdef NDEBUG
#error Assertions required
#endif

typedef uint8_t Signature[AXIS_DSA_SIG];
typedef struct {
    uint8_t node[32], pk[AXIS_DSA_PK], epoch[32], address[4];
} Entry;
static const char directory[] = "AXIS lab directory";
static int matches(const Entry *e, const SigningKey *k) {
    uint8_t node[32];
    axis_node_id(node, k->seed);
    return !memcmp(node, e->node, 32) && !memcmp(e->pk, k->auth.pk, sizeof e->pk);
}
// The fixture supplies eligibility. Production needs an authenticated
// liveness snapshot, not a caller-provided eligibility flag.
static const Entry *select_online(const Entry *entries, const int *online, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (online[i]) return entries + i;
    return NULL;
}
typedef struct {
    uint8_t network[32], serial[32], delegate[32], epoch[32], address[4], expires[8];
    uint8_t bearer[AXIS_DSA_PK];
} LabGrant;
typedef struct {
    uint8_t grant[32], node[32], pk[AXIS_DSA_PK];
} Claim;
typedef struct {
    Claim claim;
    Signature bearer, device;
} Application;
typedef struct {
    LabGrant grant;
    Signature admin;
    Application app;
    Signature receipt;
} Certificate;
static const char issue[] = "AXIS lab one peer grant";
static const char bind_device[] = "AXIS lab invitation holder";
static const char possess[] = "AXIS lab device";
static const char redeem[] = "AXIS lab redemption";

static void apply(Application *a, const LabGrant *g, const uint8_t seed[32], const SigningKey *device) {
    uint8_t pk[AXIS_DSA_PK], sk[AXIS_DSA_SK];
    invitation_key(pk, sk, seed);
    axis_sha3(a->claim.grant, (const uint8_t *)g, sizeof *g);
    axis_node_id(a->claim.node, device->seed);
    memcpy(a->claim.pk, device->auth.pk, sizeof a->claim.pk);
    assert(!axis_dsa_sign(a->bearer, &a->claim, sizeof a->claim, bind_device, sk));
    axis_wipe(sk, sizeof sk);
    assert(!axis_dsa_sign(a->device, &a->claim, sizeof a->claim, possess, device->sk));
}
// Pins and current delegate eligibility come from trusted local state.
// Expiry governs redemption. A certified member persists until withdrawal.
static int authorized(const Certificate *c, const uint8_t *root, const Entry *delegate) {
    const LabGrant *g = &c->grant;
    const Application *a = &c->app;
    uint8_t hash[32];
    axis_sha3(hash, root, AXIS_DSA_PK);
    if (memcmp(hash, g->network, 32)) return 0;
    if (!delegate || memcmp(delegate->epoch, g->epoch, 32)) return 0;
    axis_sha3(hash, delegate->pk, AXIS_DSA_PK);
    if (memcmp(hash, g->delegate, 32)) return 0;
    axis_sha3(hash, (const uint8_t *)g, sizeof *g);
    return !memcmp(hash, a->claim.grant, 32) &&
           !axis_dsa_verify(c->admin, g, sizeof *g, issue, root) &&
           !axis_dsa_verify(a->bearer, &a->claim, sizeof a->claim, bind_device, g->bearer) &&
           !axis_dsa_verify(a->device, &a->claim, sizeof a->claim, possess, a->claim.pk);
}
static int admitted(const Certificate *c, const uint8_t *root, const Entry *delegate) {
    return authorized(c, root, delegate) &&
           !axis_dsa_verify(c->receipt, &c->app.claim, sizeof(Claim), redeem, delegate->pk);
}
// One private directory per network and delegate. Never overwrite a serial.
// Commit before signing. Incomplete records fail closed after a crash.
static int consume(Certificate *c, const uint8_t *root, const Entry *entry, const SigningKey *d, uint64_t now) {
    uint64_t until = 0;
    for (int i = 7; i >= 0; i--) until = until * 256 + c->grant.expires[i];
    if (now >= until || !entry || !matches(entry, d) || !authorized(c, root, entry)) return 0;
    char name[65];
    hex(name, c->grant.serial, 32);
    int fd = open(name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) return 0;
    const Claim *claim = &c->app.claim;
    int ok = write(fd, claim, sizeof *claim) == sizeof *claim && !fsync(fd);
    if (close(fd) || !ok) return 0;
    int dir = open(".", O_RDONLY | O_DIRECTORY);
    if (dir < 0) return 0;
    ok = !fsync(dir);
    if (close(dir) || !ok) return 0;
    return !axis_dsa_sign(c->receipt, claim, sizeof *claim, redeem, d->sk);
}
#include "offline-pair.h"

int main(void) {
    enum { N = SLOTS - 1 }; // the admitted device fills the last slot
    static SigningKey peers[N];
    static Entry entries[N];
    int online[N] = {0};
    SigningKey admin, a, b;
    generate_key(&admin);
    assert(!select_online(entries, online, N));
    for (int i = 0; i < N; i++) {
        generate_key(peers+i);
        axis_node_id(entries[i].node, peers[i].seed);
        memcpy(entries[i].pk, peers[i].auth.pk, AXIS_DSA_PK);
        randombytes(entries[i].epoch, 32);
        entries[i].address[0] = 10;
        entries[i].address[3] = i+2;
        online[i] = i > 0;
    }
    Signature signature;
    assert(!axis_dsa_sign(signature, entries, sizeof entries, directory, admin.sk));
    const Entry *selected = select_online(entries, online, N);
    assert(selected == entries+1);
    const SigningKey *agent = peers+(selected-entries);
    uint8_t root[AXIS_DSA_PK], seed[32], sk[AXIS_DSA_SK];
    memcpy(root, admin.auth.pk, sizeof root);
    Certificate c = {.grant = {.address = {10,0,0,1}, .expires = {2}}};
    LabGrant *g = &c.grant;
    axis_sha3(g->network, root, sizeof root);
    axis_sha3(g->delegate, selected->pk, AXIS_DSA_PK);
    memcpy(g->epoch, selected->epoch, 32);
    randombytes(g->serial, 32);
    randombytes(seed, 32);
    invitation_key(g->bearer, sk, seed);
    axis_wipe(sk, sizeof sk);
    assert(!axis_dsa_sign(c.admin, g, sizeof *g, issue, admin.sk));
    axis_wipe(&admin, sizeof admin);
    assert(!axis_dsa_verify(signature, entries, sizeof entries, directory, root));
    entries[0].epoch[0] ^= 1;
    assert(axis_dsa_verify(signature, entries, sizeof entries, directory, root));
    entries[0].epoch[0] ^= 1;
    // Neither recipient existed at issuance. Both have a copy of one invitation.
    generate_key(&a);
    generate_key(&b);
    apply(&c.app, g, seed, &a);
    Certificate copy = c;
    apply(&copy.app, g, seed, &b);
    axis_wipe(seed, sizeof seed);
    Entry rejoined = *selected;
    rejoined.epoch[0] ^= 1;
    assert(!consume(&c, root, &rejoined, agent, 1));
    assert(!consume(&c, root, NULL, agent, 1));
    assert(!consume(&c, root, entries, peers, 1));
    assert(!consume(&c, root, selected, agent, 2));
    assert(!consume(&c, root, selected, &b, 1));
    assert(!consume(&c, b.auth.pk, selected, agent, 1));
    g->address[3] ^= 1;
    assert(!consume(&c, root, selected, agent, 1));
    g->address[3] ^= 1;
    c.app.bearer[0] ^= 1;
    assert(!consume(&c, root, selected, agent, 1));
    c.app.bearer[0] ^= 1;
    c.app.device[0] ^= 1;
    assert(!consume(&c, root, selected, agent, 1));
    c.app.device[0] ^= 1;
    assert(!admitted(&c, root, selected));
    assert(authorized(&c, root, selected) && authorized(&copy, root, selected));
    pid_t child[2];
    for (int i = 0; i < 2; i++) {
        child[i] = fork();
        assert(child[i] >= 0);
        if (!child[i]) {
            Certificate *pending = i ? &copy : &c;
            if (!consume(pending, root, selected, agent, 1)) _exit(1);
            save_exact("winner", pending, sizeof *pending);
            _exit(0);
        }
    }
    int count = 0;
    for (int i = 0; i < 2; i++) {
        int status;
        assert(waitpid(child[i], &status, 0) == child[i] && WIFEXITED(status));
        count += WEXITSTATUS(status) == 0;
    }
    assert(count == 1);
    assert(!consume(&c, root, selected, agent, 1) && !consume(&copy, root, selected, agent, 1));
    Certificate winner;
    read_exact("winner", &winner, sizeof winner, 1);
    assert(admitted(&winner, root, selected));
    int first = !memcmp(&winner.app.claim, &c.app.claim, sizeof(Claim));
    Certificate loser = first ? copy : c;
    memcpy(loser.receipt, winner.receipt, sizeof loser.receipt);
    assert(!admitted(&loser, root, selected));
    printf("Offline grant, concurrent copies, persistent replay and substitution checks passed (%zu bytes)\n", sizeof winner);
    assert(!memcmp(selected->epoch, winner.grant.epoch, 32));
    for (int i = 0; i < N; i++) {
        assert(matches(entries+i, peers+i));
        assert(memcmp(entries[i].address, winner.grant.address, 4));
        assert(memcmp(entries[i].node, winner.app.claim.node, 32));
        assert(memcmp(entries[i].pk, winner.app.claim.pk, AXIS_DSA_PK));
        pair_test(&winner, first ? &a : &b, peers+i, entries+i);
    }
    printf("%d members, %zu public record bytes, %d sequential E047 device pairs with two-way traffic and removal passed\n",
           N+1, sizeof entries + sizeof signature + sizeof winner, N);
    axis_wipe(&a, sizeof a);
    axis_wipe(&b, sizeof b);
    axis_wipe(peers, sizeof peers);
}
