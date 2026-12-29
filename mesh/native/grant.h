// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// An administrator signs exactly one reservation on the current checkpoint.
// Only the last record can be appended. It has a fixed address and peer role.
typedef struct {
    uint8_t network[32], serial[32], id[32];
    Public auth;
    Hints hints;
} Claim;
static int designated(const Policy *p) {
    const Grant *g = &p->delegation.grant;
    for (int i=0; i<p->count; i++)
        if (!memcmp(g->delegate, p->nodes[i].admission, 32)) return i;
    return -1;
}
static uint64_t valid_until(const uint8_t *data) {
    uint64_t t = 0;
    for (int i=7; i>=0; i--) t = t*256 + data[i];
    return t;
}
static int approved(const Bundle *v, const Claim *c) {
    const Delegation *d = &v->p.delegation;
    return !axis_dsa_verify(d->proof, c, sizeof *c, "AXIS bearer v7", d->grant.bearer) &&
           !axis_dsa_verify(d->device, c, sizeof *c, "AXIS claim v7", c->auth.pk);
}
static MemberInfo peer_info(const Card *card) {
    MemberInfo m = {.role="peer", .endpoint="-", .subnet="-"};
    snprintf(m.name, sizeof m.name, "member-%.12s", card->key);
    return m;
}
static int root_signature(Bundle *v) {
    return !axis_dsa_verify(v->sig, encoded(v), policy_size(&v->p), DIRECTORY, v->p.admin);
}
static int verified_signature(Bundle *v) {
    Policy *p = &v->p;
    if (!p->delegation.claimed) return root_signature(v);
    Delegation *d = &p->delegation;
    int j = p->count - 1, agent = designated(p);
    if (d->claimed != 1 || j < 1 || agent < 0 || agent >= j || p->version[20]) return 0;
    const Card *card = p->nodes+j;
    const Grant *g = &d->grant;
    MemberInfo m = peer_info(card);
    if (memcmp(&m, &p->info[j], sizeof m) || memcmp(card->ip, g->ip, 16) ||
        memcmp(card->admission, g->serial, 32) || memcmp(card->alternate, (uint8_t[60]){0}, 60)) return 0;
    // Authenticate the exact parent before interpreting the new identity.
    static Bundle parent;
    parent = *v;
    parent.p.count--;
    parent.p.delegation = (Delegation){.grant=*g};
    char *end;
    long long rev = strtoll(p->version, &end, 10);
    if (*end || rev <= 1 || rev >= INT64_MAX) return 0;
    char canonical[sizeof p->version] = {0};
    snprintf(canonical, sizeof canonical, "%lld", rev);
    if (memcmp(canonical, p->version, sizeof canonical)) return 0;
    memset(parent.p.version, 0, sizeof p->version);
    snprintf(parent.p.version, sizeof p->version, "%lld", rev-1);
    if (!root_signature(&parent)) return 0;
    Claim c = {.auth=card->auth, .hints=card->hints};
    axis_sha3(c.network, p->admin, sizeof p->admin);
    memcpy(c.serial, g->serial, 32);
    if (card->key[64] || strspn(card->key, "0123456789abcdef") != 64) return 0;
    unhex(c.id, card->key);
    return approved(v, &c) && !axis_dsa_verify(d->receipt, &c, sizeof c, "AXIS redemption v7", p->nodes[agent].auth.pk);
}
