// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// Networks for members on one host. A member's process translates its own datagrams as its provider
// would and hands them to the receiver's socket on loopback, with the outer source in front. Each
// table has one writer, its member. No loss, delay or limit on flows is modelled.
#include <stdatomic.h>
#include <sys/mman.h>
enum { OPEN, FULL_CONE, BY_ADDRESS, BY_PORT, HOME_POOL, SEQUENTIAL, RANDOM, RANDOM_POOL, PHONE, NO_UDP, NETWORKS };
enum { ANY_SOURCE, KNOWN_ADDRESS, KNOWN_PORT };
static const struct { const char *name; int keeps_port, per_destination, filter, addresses; } network[NETWORKS] = {
    [OPEN] =        {"public address",                          1, 0, ANY_SOURCE, 1},
    [FULL_CONE] =   {"fixed port, admits anyone",               0, 0, ANY_SOURCE, 1},
    [BY_ADDRESS] =  {"fixed port, admits known addresses",      0, 0, KNOWN_ADDRESS, 1},
    [BY_PORT] =     {"fixed port, admits known ports",          0, 0, KNOWN_PORT, 1},
    [HOME_POOL] =   {"fixed port, address by destination",      1, 0, KNOWN_PORT, 3},
    // As measured on a home line toward one carrier: two addresses at random, a counter on each, and
    // other customers who take about 100 ports a second.
    [SEQUENTIAL] =  {"next port for every destination",         0, 1, KNOWN_PORT, 2},
    [RANDOM] =      {"random port for every destination",       0, 2, KNOWN_PORT, 1},
    [RANDOM_POOL] = {"random port and address by destination",  0, 2, KNOWN_PORT, 3},
    // As measured on a phone: each destination has counters of its own, and a local port uses one of
    // three. To one observer after another that looks random. 40 sockets to one got three runs of ports.
    [PHONE] =       {"own counters for every destination",      0, 3, KNOWN_PORT, 1},
    [NO_UDP] =      {"no UDP",                                  0, 0, KNOWN_PORT, 1},
};
enum { NAT_MEMBERS = 5, FLOWS = 1 << 15, ADMITTED = 1 << 18, SERVICE_NET = 200, BROKER_NET = 201,
       ADDRESSES = 3 };
static int others_per_second = 100;
// Cautious firewalls, off at 0: flows allowed to one member, different ports at one address before that
// address is taken for a scanner or its target and blocked, and seconds until a silent flow closes.
static int most_flows, most_ports, idle_seconds;
typedef struct { uint32_t ip; uint16_t port; } Outer; // host order
static struct Nat {
    int type;
    _Atomic int flows;
    uint16_t next[ADDRESSES];
    int64_t counted[ADDRESSES];
    struct { Outer to; uint16_t local, outer, address; } flow[FLOWS];
    _Atomic int at[ADDRESSES][65536]; // by outer address and port: flow + 1
    _Atomic uint64_t admitted[ADMITTED];
    _Atomic int64_t used[ADMITTED]; // when a packet last went out
    _Atomic int scanned[1 << 8]; // ports touched, by the other network
    _Atomic uint16_t last[1 << 8];
} *nat; // by member, shared
static int me;

static Outer outer_address(int net, int i, uint16_t port) { return (Outer){0x0b000001 + ((uint32_t)net << 16) + i, port}; }
static struct sockaddr_in to_socket(Outer o) {
    return (struct sockaddr_in){.sin_family = AF_INET, .sin_port = htons(o.port), .sin_addr.s_addr = htonl(o.ip)};
}
static Outer from_socket(const struct sockaddr_in *a) { return (Outer){ntohl(a->sin_addr.s_addr), ntohs(a->sin_port)}; }
static struct sockaddr_in loopback(uint16_t port) { return to_socket((Outer){INADDR_LOOPBACK, port}); }
static int which_address(int m, uint32_t other) { return (other ^ other >> 8 ^ other >> 16) % network[nat[m].type].addresses; }
static void nat_open(const int *types, int members) {
    nat = mmap(NULL, NAT_MEMBERS * sizeof *nat, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    CHECK(nat != MAP_FAILED, "no shared memory");
    for (int i = 0; i < members; i++) {
        nat[i].type = types[i];
        randombytes((uint8_t *)nat[i].next, sizeof nat[i].next);
    }
}
static uint16_t count_destination(Outer to, uint16_t local) {
    static struct { Outer to; int part; uint16_t next; } counter[4096];
    static int counters;
    int part = local * 2654435761u >> 30, i = 0; // half the ports share a counter, a quarter each the others
    if (part == 3) part = 0;
    while (i < counters && (counter[i].to.ip != to.ip || counter[i].to.port != to.port || counter[i].part != part)) i++;
    if (i == counters) {
        CHECK(counters < 4096, "too many destinations");
        counter[counters].to = to, counter[counters].part = part;
        randombytes((uint8_t *)&counter[counters++].next, 2);
    }
    return ++counter[i].next;
}
static int suspicious(struct Nat *n, Outer other, uint16_t port) {
    int net = (other.ip >> 16) & 255;
    if (!most_ports || net >= SERVICE_NET) return 0;
    if (atomic_exchange(&n->last[net], port) != port) atomic_fetch_add(&n->scanned[net], 1);
    return atomic_load(&n->scanned[net]) > most_ports;
}
static uint16_t count_up(struct Nat *n, int address) {
    int64_t t = millis();
    if (n->counted[address]) n->next[address] += (t - n->counted[address]) * others_per_second / 1000;
    n->counted[address] = t;
    return ++n->next[address];
}
static uint64_t admission(uint16_t outer, Outer from, int filter) {
    return (uint64_t)from.ip << 32 | (uint32_t)(filter == KNOWN_PORT ? from.port : 0) << 16 | outer;
}
static _Atomic uint64_t *admission_slot(struct Nat *n, uint64_t key) {
    uint32_t h = (key * 0x9e3779b97f4a7c15u) >> 40;
    for (int i = 0; i < ADMITTED; i++) {
        _Atomic uint64_t *slot = &n->admitted[(h + i) % ADMITTED];
        uint64_t seen = atomic_load(slot);
        if (!seen || seen == key) return slot;
    }
    net_fail("the admission table is full");
}
// The source that `to` sees for a packet from this local port, and the state it leaves behind.
static Outer translate(uint16_t local, Outer to) {
    struct Nat *n = nat + me;
    int type = n->type, i, count = atomic_load(&n->flows), each = network[type].per_destination;
    for (i = 0; i < count; i++)
        if (n->flow[i].local == local && (!each || (n->flow[i].to.ip == to.ip && n->flow[i].to.port == to.port))) break;
    if (i == count) {
        CHECK(count < FLOWS, "too many flows");
        uint16_t outer = local, address = which_address(me, to.ip);
        if (each == 1) {
            uint8_t r;
            randombytes(&r, 1);
            address = r % network[type].addresses;
        }
        if (!network[type].keeps_port) do {
            if (each == 1) outer = count_up(n, address);
            else if (each == 3) outer = count_destination(to, local);
            else randombytes((uint8_t *)&outer, 2);
        } while (outer < 1024 || atomic_load(&n->at[address][outer]));
        n->flow[i].to = to, n->flow[i].local = local, n->flow[i].outer = outer, n->flow[i].address = address;
        for (int k = 0; k < ADDRESSES; k++) if (!each || k == address) atomic_store(&n->at[k][outer], i + 1);
        atomic_store(&n->flows, count + 1);
    }
    uint64_t key = admission(n->flow[i].outer, to, KNOWN_PORT);
    _Atomic uint64_t *slot = admission_slot(n, key);
    if (!atomic_load(slot)) { // a flow is one local port and one destination
        static int flows;
        if (most_flows && flows >= most_flows) return (Outer){0};
        flows++;
        atomic_store(slot, key);
    }
    key = admission(n->flow[i].outer, to, network[type].filter);
    slot = admission_slot(n, key);
    atomic_store(slot, key);
    atomic_store(&n->used[slot - n->admitted], millis());
    if (suspicious(n, to, to.port)) return (Outer){0};
    return outer_address(1 + me, each ? n->flow[i].address : which_address(me, to.ip), n->flow[i].outer);
}
// The local port behind an outer one, or 0 where the network drops the packet.
static uint16_t admit(int m, Outer at, Outer from) {
    struct Nat *n = nat + m;
    int address = (at.ip & 255) - 1, filter = network[n->type].filter;
    if (n->type == NO_UDP || address < 0 || address >= network[n->type].addresses) return 0;
    int i = atomic_load(&n->at[address][at.port]) - 1, blocked = most_ports && atomic_load(&n->scanned[(from.ip >> 16) & 255]) > most_ports;
    if (i < 0) suspicious(n, from, at.port); // an unasked packet to another closed port
    if (i < 0 || blocked || (!network[n->type].per_destination && address != which_address(m, from.ip))) return 0;
    if (network[n->type].per_destination && (n->flow[i].to.ip != from.ip || n->flow[i].to.port != from.port)) return 0;
    uint64_t key = admission(at.port, from, filter);
    _Atomic uint64_t *slot = admission_slot(n, key);
    if (filter == ANY_SOURCE) return n->flow[i].local;
    if (atomic_load(slot) != key || (idle_seconds && millis() > atomic_load(&n->used[slot - n->admitted]) + idle_seconds * 1000)) return 0;
    return n->flow[i].local;
}
static ssize_t deliver(int fd, const void *b, size_t n, Outer source, uint16_t port) {
    uint8_t frame[2100];
    struct sockaddr_in real = loopback(port);
    CHECK(n + sizeof source <= sizeof frame, "oversized datagram");
    memcpy(frame, &source, sizeof source);
    memcpy(frame + sizeof source, b, n);
    return sendto(fd, (char *)frame, n + sizeof source, 0, (struct sockaddr *)&real, sizeof real) < 0 ? -1 : (ssize_t)n;
}
static ssize_t unwrap(int fd, void *b, size_t n, Outer *source, uint16_t *port) {
    uint8_t frame[2100];
    struct sockaddr_in a = {0};
    socklen_t len = sizeof a;
    ssize_t r = recvfrom(fd, (char *)frame, sizeof frame, 0, (struct sockaddr *)&a, &len);
    if (r < 0) return r;
    if (r < (ssize_t)sizeof *source || ntohl(a.sin_addr.s_addr) != INADDR_LOOPBACK) { errno = EAGAIN; return -1; }
    memcpy(source, frame, sizeof *source);
    if (port) *port = ntohs(a.sin_port);
    r -= sizeof *source;
    memcpy(b, frame + sizeof *source, (size_t)r < n ? (size_t)r : n);
    return r;
}
static uint16_t local_port(int fd) {
    struct sockaddr_in a = {.sin_family = AF_INET};
    socklen_t n = sizeof a;
    getsockname(fd, (struct sockaddr *)&a, &n);
    if (!a.sin_port) { // not bound before its first packet
        a = loopback(0);
        bind(fd, (struct sockaddr *)&a, sizeof a);
        getsockname(fd, (struct sockaddr *)&a, &n);
    }
    return ntohs(a.sin_port);
}
