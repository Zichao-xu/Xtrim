// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Network-local /32s in RFC 1918 space. At most SLOTS addresses can already be taken.
static void assign_ip(char ip[16], const Policy *p) {
    uint8_t prefix[2];
    randombytes(prefix, sizeof prefix);
    for (int i = 1; i <= SLOTS + 1; i++) {
        snprintf(ip, 16, "10.%u.%u.%d", prefix[0], prefix[1], i);
        if (member_index(p, ip) < 0) return;
    }
    CHECK(0, "address allocation failed");
}
static void create_network(const char *path, const char *endpoint) {
    CHECK(access("network", F_OK) && errno == ENOENT, "already enrolled");
    Policy *p = &b.p;
    strcpy(p->magic, "AXISPQ7");
    strcpy(p->version, "1");
    Card *c = p->nodes;
    assign_ip(c->ip, p);
    gather_hints(&c->hints);
    gather_alternates(c->hints.v4, c->alternate, sizeof c->alternate / sizeof c->alternate[0]);
    SigningKey k;
    credentials("node.pq", &k, 1);
    uint8_t id[32];
    axis_node_id(id, k.seed);
    hex(c->key, id, 32);
    c->auth = k.auth;
    axis_wipe(&k, sizeof k);
    p->count = 1;
    MemberInfo *info = p->info;
    CHECK(strlen(endpoint) < sizeof info->endpoint, "invalid endpoint");
    strcpy(info->endpoint, endpoint);
    strcpy(info->role, "peer");
    strcpy(info->subnet, "-");
    strcpy(info->name, "member-1");
    validate(p);
    administrator(&k);
    seal_roster(&b, &k, NULL);
    persist(&b);
    if (path) publish(path, &b);
    printf("Joined as %s. Administrator locked. Back up admin.vault privately.\n", c->ip);
}
static void recover(const char *file, const char *dir) {
    if (dir) bundle(dir, &b);
    else {
        read_bundle("network", &b, 1);
        verify(&b);
    }
    if (dir && !access("network", F_OK)) {
        read_bundle("network", &next, 1);
        verify(&next);
        CHECK(!memcmp(b.p.admin, next.p.admin, sizeof b.p.admin), "administrator mismatch");
        CHECK(version(b.p.version) > version(next.p.version) || !memcmp(&b, &next, sizeof b),
              "stale or conflicting membership");
    }
    SigningKey k;
    Vault v = admin_key(&k, file, 0);
    CHECK(!memcmp(k.auth.pk, b.p.admin, sizeof b.p.admin), "administrator mismatch");
    axis_wipe(&k, sizeof k);
    save_exact("admin.vault", &v, sizeof v);
    if (dir) persist(&b);
    fingerprint(&b.p);
    puts("Restored locked administrator. No member identity imported.");
}
