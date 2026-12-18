// Format 4 retains its byte layout, signature, row length and KDF transcript.
// Format 5 is for direct membership only. LAN and hub frames are unchanged.
typedef struct {
    uint8_t ct[AXIS_MLKEM_CT_LEN], encrypted[LEGACY][32], tag[16];
} OldBox;
typedef struct {
    char magic[8], version[21];
    uint8_t count, hub;
    Card nodes[LEGACY];
    uint8_t admin[AXIS_DSA_PK];
    OldBox boxes[LEGACY];
} OldPolicy;
typedef struct { OldPolicy p; uint8_t sig[AXIS_DSA_SIG]; } OldBundle;
static OldBundle legacy;
static int group(const Policy *p) { return managed_group(p) || !memcmp(p->magic, "AXISPQ5", 8); }
static size_t row_bytes(const Policy *p) { return (group(p) ? V6_SLOTS : LEGACY) * 32; }
static const char *purpose_policy(const Policy *p) { return directory_group(p) ? "AXIS signed directory v7" : managed_group(p) ? "AXIS managed roster v6" : group(p) ? "AXIS direct roster v5" : POLICY; }
// Preserve the old transport envelope for sync and invitations. Format 7
// stores just the signed prefix, live records and signature on disk.
typedef struct {
    char magic[8], version[21];
    uint8_t count, hub;
    Card nodes[V6_SLOTS];
    uint8_t admin[AXIS_DSA_PK];
    Box boxes[V6_SLOTS];
    MemberInfo info[V6_SLOTS];
    uint8_t sig[AXIS_DSA_SIG];
} Wire;
typedef struct {
    char magic[8], version[21];
    uint8_t count, hub, admin[AXIS_DSA_PK];
    Delegation delegation;
} Header;
typedef struct { Card card; MemberInfo info; } Entry;
static Wire wire;
static size_t directory_size(int count) { return sizeof(Header) + count * sizeof(Entry); }
_Static_assert(sizeof(Header) + SLOTS * sizeof(Entry) + AXIS_DSA_SIG <= sizeof(Wire), "directory capacity");
static size_t policy_size(const Policy *p) {
    return directory_group(p) ? directory_size(p->count) :
           group(p) ? offsetof(Wire, sig) : sizeof(OldPolicy);
}
static void pack(Wire *w, const Bundle *v) {
    const Policy *p = &v->p;
    if (directory_group(p)) {
        Header h = {.count=p->count, .delegation=p->delegation};
        memcpy(h.magic, p->magic, 8);
        memcpy(h.version, p->version, 21);
        memcpy(h.admin, p->admin, sizeof h.admin);
        memset(w, 0, sizeof *w);
        uint8_t *raw = (uint8_t *)w;
        memcpy(raw, &h, sizeof h);
        for (int i=0; i<p->count; i++) {
            Entry e = {p->nodes[i],p->info[i]};
            memcpy(raw + directory_size(i), &e, sizeof e);
        }
        memcpy(raw + directory_size(p->count), v->sig, sizeof v->sig);
    } else {
        memcpy(w, p, offsetof(Policy,nodes));
        memcpy(w->nodes, p->nodes, sizeof w->nodes);
        memcpy(w->admin, p->admin, sizeof w->admin);
        memcpy(w->boxes, p->boxes, sizeof w->boxes);
        memcpy(w->info, p->info, sizeof w->info);
        memcpy(w->sig, v->sig, sizeof w->sig);
    }
}
static int unpack(Bundle *v, const Wire *w, size_t n) {
    Policy *p=&v->p;
    memset(v, 0, sizeof *v);
    if (!memcmp(w->magic, "AXISPQ7", 8)) {
        Header h;
        const uint8_t *raw = (const uint8_t *)w;
        if (n < sizeof h) return 0;
        memcpy(&h, raw, sizeof h);
        if (!h.count || h.hub || h.count > SLOTS) return 0;
        size_t end = directory_size(h.count);
        if (n != end + sizeof v->sig && n != sizeof *w) return 0;
        for (size_t i=end+sizeof v->sig; i<n; i++) if (raw[i]) return 0;
        memcpy(p, &h, offsetof(Policy, nodes));
        memcpy(p->admin, h.admin, sizeof h.admin);
        p->delegation=h.delegation;
        for (int i=0; i<h.count; i++) {
            Entry e;
            memcpy(&e, raw + directory_size(i), sizeof e);
            p->nodes[i]=e.card;
            p->info[i]=e.info;
        }
        memcpy(v->sig, raw+end, sizeof v->sig);
    } else {
        if (n != sizeof *w || w->count > V6_SLOTS) return 0;
        memcpy(p, w, offsetof(Policy,nodes));
        memcpy(p->nodes, w->nodes, sizeof w->nodes);
        memcpy(p->admin, w->admin, sizeof w->admin);
        memcpy(p->boxes, w->boxes, sizeof w->boxes);
        memcpy(p->info, w->info, sizeof w->info);
        memcpy(v->sig, w->sig, sizeof w->sig);
    }
    return group(p);
}
static void convert(Bundle *b, int decode_old) {
    OldPolicy *o = &legacy.p;
    Policy *p = &b->p;
#define COPY(old, current) do { if (decode_old) memcpy(current, old, sizeof(old)); else memcpy(old, current, sizeof(old)); } while (0)
    COPY(o->magic, p->magic);
    COPY(o->version, p->version);
    COPY(o->nodes, p->nodes);
    COPY(o->admin, p->admin);
    COPY(legacy.sig, b->sig);
    for (int i = 0; i < LEGACY; i++) {
        COPY(o->boxes[i].ct, p->boxes[i].ct);
        COPY(o->boxes[i].encrypted, p->boxes[i].encrypted);
        COPY(o->boxes[i].tag, p->boxes[i].tag);
    }
#undef COPY
    if (decode_old) {
        p->count = o->count;
        p->hub = o->hub;
    } else {
        o->count = p->count;
        o->hub = p->hub;
    }
}
static const void *encoded(Bundle *b) {
    if (group(&b->p)) { pack(&wire, b); return &wire; }
    convert(b, 0);
    return &legacy;
}
static void read_bundle(const char *path, Bundle *b, int secret) {
    struct stat st;
    CHECK(!lstat(path, &st), "cannot read membership");
    if (st.st_size == sizeof legacy) {
        read_exact(path, &legacy, sizeof legacy, secret);
        CHECK(!memcmp(legacy.p.magic, "AXISPQ4", 8), "invalid membership signature or format");
        convert(b, 1);
    } else {
        CHECK(st.st_size >= 8 && (size_t)st.st_size <= sizeof wire, "invalid file size");
        read_exact(path, &wire, st.st_size, secret);
        CHECK(unpack(b, &wire, st.st_size), "invalid membership signature or format");
    }
}
static int member_index(const Policy *p, const char *ip) {
    for (int i = 0; i < p->count; i++)
        if (!strcmp(ip, p->nodes[i].ip)) return i;
    return -1;
}
static void check_info(const Policy *p, int i) {
    const MemberInfo *m = p->info + i;
    CHECK(!m->name[63] && m->name[0] && !m->role[4] && !m->endpoint[15] &&
          (!strcmp(m->role, "peer") || !strcmp(m->role, "exit")), "invalid member metadata");
    for (const unsigned char *s = (const unsigned char *)m->name; *s; s++)
        CHECK(*s > 32 && *s != 127 && *s != '"' && *s != '\\', "invalid name");
    if (!strcmp(m->endpoint, "-")) {
        CHECK(strcmp(m->role, "exit"), "an exit requires an endpoint");
        return;
    }
    Addr a = {0};
    a.v4.sin_family = AF_INET;
    CHECK(inet_pton(AF_INET, m->endpoint, &a.v4.sin_addr) == 1 && valid_address(&a) &&
          member_index(p, m->endpoint) < 0, "invalid or overlapping endpoint");
    for (int j = 0; j < i; j++)
        CHECK(strcmp(m->endpoint, p->info[j].endpoint), "duplicate endpoint");
}
static void read_map(Policy *p, const char *file) {
    FILE *f = fopen(file, "r");
    CHECK(f, "cannot open direct map");
    char line[256], ip[16], extra;
    while (fgets(line, sizeof line, f)) {
        MemberInfo m = {0};
        CHECK(sscanf(line, "%15s %63s %15s %4s %c", ip, m.name, m.endpoint, m.role, &extra) == 4,
              "expected ADDRESS NAME ENDPOINT|- peer|exit");
        int i = member_index(p, ip);
        CHECK(i >= 0 && !p->info[i].name[0], "unknown or repeated member");
        p->info[i] = m;
    }
    CHECK(!ferror(f), "cannot read direct map");
    fclose(f);
}
static void roster(const Policy *p, const SigningKey *k, int json) {
    uint8_t id[32], digest[32];
    char key[65], network[65];
    axis_node_id(id, k->seed);
    hex(key, id, 32);
    axis_sha3(digest, p->admin, sizeof p->admin);
    hex(network, digest, 32);
    if (json)
        printf("{\"format\":%d,\"network\":\"%s\",\"members\":[", directory_group(p) ? 7 : managed_group(p) ? 6 : group(p) ? 5 : 4, network);
    else
        puts("Signed members (availability not checked)");
    for (int i = 0; i < p->count; i++) {
        const Card *c = p->nodes + i;
        const MemberInfo *m = p->info + i;
        int self = !strcmp(c->key, key) && !memcmp(&k->auth, &c->auth, sizeof k->auth);
        int exit_ok = group(p) ? !strcmp(m->role, "exit") : p->count == 2 && !p->hub && !self;
        if (json)
            printf("%s{\"id\":\"%s\",\"ip\":\"%s\",\"name\":\"%s\",\"self\":%s,\"exit\":%s}",
                   i ? "," : "", c->key, c->ip, m->name, self ? "true" : "false", exit_ok ? "true" : "false");
        else if (group(p))
            printf("%s  %s  %s  %s  %s\n", c->ip, self ? "self" : "peer", m->name, m->role, c->key);
        else
            printf("%s  %s\n", c->ip, self ? "self" : "peer");
    }
    if (json) puts("]}");
}
