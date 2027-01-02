// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#define DIRECTORY "AXIS signed directory v7"
// Format 7 on disk and on the wire: the signed header, live records and signature.
typedef struct {
    char magic[8], version[21];
    uint8_t count, admin[AXIS_DSA_PK];
    Delegation delegation;
} Header;
typedef struct { Card card; MemberInfo info; } Entry;
static size_t directory_size(int count) { return sizeof(Header) + count * sizeof(Entry); }
typedef struct { uint8_t raw[sizeof(Header) + SLOTS * sizeof(Entry) + AXIS_DSA_SIG]; } Wire;
static Wire wire;
static size_t policy_size(const Policy *p) { return directory_size(p->count); }
static void pack(Wire *w, const Bundle *v) {
    const Policy *p = &v->p;
    Header h = {.count=p->count, .delegation=p->delegation};
    memcpy(h.magic, p->magic, 8);
    memcpy(h.version, p->version, 21);
    memcpy(h.admin, p->admin, sizeof h.admin);
    memset(w, 0, sizeof *w);
    memcpy(w->raw, &h, sizeof h);
    for (int i=0; i<p->count; i++) {
        Entry e = {p->nodes[i],p->info[i]};
        memcpy(w->raw + directory_size(i), &e, sizeof e);
    }
    memcpy(w->raw + directory_size(p->count), v->sig, sizeof v->sig);
}
static int unpack(Bundle *v, const Wire *w, size_t n) {
    Policy *p=&v->p;
    Header h;
    memset(v, 0, sizeof *v);
    if (n < sizeof h) return 0;
    memcpy(&h, w->raw, sizeof h);
    if (memcmp(h.magic, "AXISPQ7", 8) || !h.count || h.count > SLOTS) return 0;
    size_t end = directory_size(h.count);
    if (n != end + sizeof v->sig && n != sizeof *w) return 0;
    for (size_t i=end+sizeof v->sig; i<n; i++) if (w->raw[i]) return 0;
    memcpy(p->magic, h.magic, 8);
    memcpy(p->version, h.version, 21);
    p->count = h.count;
    memcpy(p->admin, h.admin, sizeof h.admin);
    p->delegation=h.delegation;
    for (int i=0; i<h.count; i++) {
        Entry e;
        memcpy(&e, w->raw + directory_size(i), sizeof e);
        p->nodes[i]=e.card;
        p->info[i]=e.info;
    }
    memcpy(v->sig, w->raw+end, sizeof v->sig);
    return 1;
}
static const void *encoded(Bundle *b) { pack(&wire, b); return &wire; }
static void read_bundle(const char *path, Bundle *b, int secret) {
    struct stat st;
    CHECK(!lstat(path, &st), "cannot read membership");
    CHECK(st.st_size >= 8 && (size_t)st.st_size <= sizeof wire, "invalid file size");
    read_exact(path, &wire, st.st_size, secret);
    CHECK(unpack(b, &wire, st.st_size), "invalid membership signature or format");
}
static int member_index(const Policy *p, const char *ip) {
    for (int i = 0; i < p->count; i++)
        if (!strcmp(ip, p->nodes[i].ip)) return i;
    return -1;
}
static void check_info(const Policy *p, int i) {
    const MemberInfo *m = p->info + i;
    CHECK(!m->name[63] && m->name[0] && !m->role[4] && !m->endpoint[15] && !m->subnet[18] &&
          (!strcmp(m->role, "peer") || !strcmp(m->role, "exit")), "invalid member metadata");
    for (const unsigned char *s = (const unsigned char *)m->name; *s; s++)
        CHECK(*s > 32 && *s != 127 && *s != '"' && *s != '\\', "invalid name");
    if (strcmp(m->subnet, "-")) {
        uint32_t base, mask;
        CHECK(private_subnet(m->subnet, &base, &mask), "invalid signed subnet");
        for (int j = 0; j < p->count; j++)
            CHECK((ntohl(inet_addr(p->nodes[j].ip)) & mask) != base, "subnet overlaps a member");
        for (int j = 0; j < i; j++) {
            uint32_t other, wide;
            if (private_subnet(p->info[j].subnet, &other, &wide))
                CHECK((base & wide) != other && (other & mask) != base, "overlapping signed subnets");
        }
    }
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
#include "live_status.h"
static void roster(const Policy *p, const SigningKey *k, int json, int brief, const char *exit, int admin) {
    uint8_t id[32], digest[32];
    char key[65], network[65];
    axis_node_id(id, k->seed);
    hex(key, id, 32);
    axis_sha3(digest, p->admin, sizeof p->admin);
    hex(network, digest, 32);
#ifndef AXIS_PACKET_FLOW
    LiveStatus live;
    int available = read_live(&live, digest, p);
#endif
    if (json)
        printf("{\"format\":7,\"network\":\"%s\",\"admin\":%s,\"exit\":\"%s\",\"members\":[", network,
               admin ? "true" : "false", exit);
    else if (brief)
        printf("%-15s  %-18s  %s\n", "Member IP", "Connection", "Name");
    else
        puts("Signed members (IP  identity  name  role  subnet  member ID  connection)");
    for (int i = 0; i < p->count; i++) {
        const Card *c = p->nodes + i;
        const MemberInfo *m = p->info + i;
        int self = !strcmp(c->key, key) && !memcmp(&k->auth, &c->auth, sizeof k->auth);
        int exit_ok = !strcmp(m->role, "exit");
        const char *name=m->name;
#ifndef AXIS_PACKET_FLOW
        if (available && !self && valid_host((const uint8_t *)live.hosts[i],
                strnlen(live.hosts[i],sizeof live.hosts[i]))) name=live.hosts[i];
#endif
        if (json) {
            printf("%s{\"id\":\"%s\",\"ip\":\"%s\",\"name\":\"%s\",\"self\":%s,\"exit\":%s,\"subnet\":\"%s\",\"subnetLocal\":%s",
                   i ? "," : "", c->key, c->ip, name, self ? "true" : "false", exit_ok ? "true" : "false", m->subnet,
                   local_subnet(m->subnet) ? "true" : "false");
#ifndef AXIS_PACKET_FLOW
            if (available && !self) {
                int path = live.path[i];
                printf(",\"path\":\"%s\",\"connection\":\"%s\"", path_label(path),
                       connection_label(path, live.local_network, 1));
                if (exit_ok && !strcmp(live.selected, c->key) && (!strcmp(exit, c->key) || !strcmp(exit, c->ip))) {
                    printf(",\"internet\":\"%s\"", internet_label(live.internet));
                    ExitView view;
                    char json[SCORE_JSON];
                    memcpy(&view,live.metrics,sizeof view);
                    if (meter_json(json,sizeof json,&view)) printf(",\"exitMetrics\":%s",json);
                }
            }
#endif
            putchar('}');
        } else {
            const char *state = self ? "This device" : "Unknown";
#ifndef AXIS_PACKET_FLOW
            if (available && !self) state = connection_label(live.path[i], live.local_network, 0);
#endif
            if (brief) printf("%-15s  %-18s  %s\n", c->ip, state, name);
            else printf("%s  %s  %s  %s  %s  %s  %s\n", c->ip, self ? "self" : "peer", name, m->role, m->subnet, c->key, state);
        }
    }
    if (json) {
#if defined(__APPLE__) && !defined(AXIS_PACKET_FLOW)
        // The engine's peer endpoint is a loopback bridge. Report the
        // actual Mesh transport separately, never an arbitrary peer list.
        printf("],\"udp_port\":%d,\"discovery_tcp\":\"%s\"}\n", HUB_PORT,
               access("no-internet", F_OK) && !getenv("AXIS_HINT_MQTT") ? CONNECT_DEFAULT_BROKERS "," CONNECT_TCP_STUN : "");
#else
        puts("]}");
#endif
    }
}
