// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// Every path to a peer over the shared outer sockets: probed, proved by the pair, and the best one kept.
#include "paths.h"
#ifndef _WIN32
#include <ifaddrs.h>
#endif

const ConnectHost *host;
const Peer *peers;
int npeers, self;
Relay relay = {.peer = -1};
int64_t now;
int udp[FAMILIES] = {-1, -1};

// Retain the Python preview's bounded probe cadence and authenticated path lease.
enum { INTERVAL = RETRY_MS, LEASE = PATH_LEASE_MS, DEADLINE = 3 * INTERVAL };
typedef struct {
    uint8_t nonce[32];
    int64_t sent;
} Challenge;
typedef struct {
    Addr announced, endpoint, pending, last;
    // Keep one challenge per cadence inside the existing path deadline.
    Challenge probes[DEADLINE / INTERVAL];
    uint8_t extra[32];
    int64_t expires, deadline, probe, answer_until, next_hint, pending_until;
    uint64_t received, seq;
    int mapped, outstanding, answers, misses;
    double rtt, loss;
} Path;
typedef struct {
    int known, active;
    unsigned cursor;
    uint8_t boot[16];
    Path paths[2];
} Link;
static Link links[SLOTS];
static int64_t started, retry_hints;
static uint64_t packets, bytes;
static int interval = INTERVAL; // toward the relay peer

void protect(int fd, int f) {
    if (host && host->protect) host->protect(fd, f);
}
int inner_address(Addr *a) {
    char text[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, ipbytes(a), text, sizeof text);
    for (int i = 0; i < npeers; i++)
        if (!strcmp(peers[i].inner, text)) return 1;
    return 0;
}
void tag(uint8_t out[32], int i, const uint8_t *msg, size_t n) {
    axis_hmac(out, peers[i].secret, 32, msg, n, NULL, 0);
}
int valid_tag(const uint8_t mac[32], int i, const uint8_t *msg, size_t n) {
    uint8_t expected[32];
    tag(expected, i, msg, n);
    return !axis_ct_compare(expected, mac, 32);
}
void filter_tag(uint8_t out[32], int peer, const uint8_t token[32], int source) {
    uint8_t msg[37] = "AXF4";
    msg[4] = source;
    memcpy(msg + 5, token, 32);
    tag(out, peer, msg, sizeof msg);
}
int send_udp(int f, Addr *a, const void *data, size_t len) {
    return udp[f] >= 0 && sendto(udp[f], data, len, 0, &a->sa, addrsize(f)) == (int)len;
}
static void check_send(int f, Addr *a, const void *b, size_t n) {
    if (!started) started = now;
    if (sendto(udp[f], b, n, 0, &a->sa, addrsize(f)) == (ssize_t)n) {
        packets++;
        bytes += n;
    }
}
// One shared receiver can see a window from every peer before
// the next poll. Size for a live list growing to capacity. Per-peer
// bridges and temporary probe sockets never carry that fan-in.
int member_udp(int f) {
    int fd = nonblock(socket(family(f), SOCK_DGRAM, 0));
    int bytes = (SLOTS - 1) * WINDOW * AXIS_HS1_LEN, current;
    socklen_t len = sizeof current;
    if (fd >= 0 && !getsockopt(fd, SOL_SOCKET, SO_RCVBUF, (char *)&current, &len) && current < bytes) {
        if (setsockopt(fd, SOL_SOCKET, SO_RCVBUF, (const char *)&bytes, sizeof bytes) ||
            getsockopt(fd, SOL_SOCKET, SO_RCVBUF, (char *)&current, &len) || current < bytes)
            fprintf(stderr, "Xtrim: UDP receive buffer below full roster budget\n");
    }
    return fd;
}
// A relay observes the outer socket, not an address inside the tunnel.
// Export only endpoints with a live challenge response.
int observed_peer(int i, int f, Addr *out) {
    if (i < 0 || i >= npeers || i == self) return 0;
    Path *p = &links[i].paths[f];
    if (now >= p->deadline || now >= p->expires || !equal(&p->last, &p->endpoint)) return 0;
    *out = p->endpoint;
    return 1;
}
static void select_path(int i) {
    Link *l = links + i;
    int best = -1;
    double score[2] = {-1, -1};
    for (int f = 0; f < 2; f++) {
        Path *p = l->paths + f;
        if (now >= p->deadline || now >= p->expires)
            continue;
        score[f] = p->rtt + 1000 * p->loss;
        if (best < 0 || score[f] < score[best])
            best = f;
    }
    // Keep IPv6 warm for immediate fallback.
    if (score[0] >= 0) best = 0;
    if (best == l->active)
        return;
    if (l->active == 0 && l->paths[0].mapped && now >= l->paths[0].deadline) {
        puts("mapped path withdrawn");
        l->paths[0].mapped = 0;
        l->paths[0].expires = 0;
        if (relay.up && host->withdrawn) host->withdrawn(i);
    }
    l->active = best;
    const char *ip = peers[i].inner;
    if (best < 0)
        printf("%s %s\n", ip, relay.up ? "relay" : "waiting");
    else
        printf("%s IPv%d %.2f ms %sdirect\n", ip, best ? 6 : 4, l->paths[best].rtt, l->paths[best].mapped ? "mapped " : "");
}
static size_t prefix(uint8_t *out) {
    memcpy(out, host->context, sizeof host->context);
    return sizeof host->context;
}
void advertise(int i, int f, const uint8_t *data) {
    Addr a = {0};
    a.sa.sa_family = family(f);
    int len = f ? 16 : 4;
    memcpy(ipbytes(&a), data, len);
    memcpy(port(&a), data + len, 2);
    if (!*port(&a) || !valid_address(&a) || udp[f] < 0)
        return;
    if (!f && inner_address(&a)) return;
    for (int j = 0; j < npeers; j++) {
        Path *other = &links[j].paths[f];
        if (i != j && other->expires > now && equal(&a, &other->endpoint))
            return;
    }
    Path *p = &links[i].paths[f];
    if (!equal(&a, &p->announced) || now >= p->expires) {
        p->announced = p->endpoint = a;
        p->deadline = p->probe = p->pending_until = p->outstanding = p->misses = 0;
        p->rtt = p->loss = 0;
    }
    p->expires = now + LEASE;
    select_path(i);
}
void connect_suggest(int i, int f, const uint8_t *endpoint, int mapped) {
    if (now < links[i].paths[f].deadline || (!f && !usable_v4(endpoint))) return;
    advertise(i, f, endpoint);
    if (!f) links[i].paths[0].mapped = mapped;
}
// Hints need not be contiguous. A repeated address is not another path.
// A discarded alternate must not keep resetting the retry backoff.
static int another_hint(const Peer *peer, const uint8_t *current) {
    for (int j = 0; j < ALTERNATES; j++)
        if (memcmp(peer->v4[j], current, 4) && usable_v4(peer->v4[j])) return 1;
    return 0;
}
// Submit the hints to the path race. Never send probes to off-link
// private IPv4 addresses. Success requires a fresh pair proof.
static void try_hints(int i) {
    Link *l = links + i;
    const Peer *p = peers + i;
    for (int f = 0; f < FAMILIES; f++) {
        if (udp[f] < 0 || now < l->paths[f].expires) continue;
        const uint8_t *ip = p->v6;
        for (int j = 0; !f && j < ALTERNATES; j++) {
            ip = p->v4[l->cursor++ % ALTERNATES];
            if (usable_v4(ip)) break;
        }
        if (f ? (ip[0] & 0xe0) != 0x20 : !usable_v4(ip)) continue;
        uint8_t candidate[18];
        int n = f ? 16 : 4;
        uint16_t port = htons(p->port);
        memcpy(candidate, ip, n);
        memcpy(candidate + n, &port, 2);
        advertise(i, f, candidate);
    }
}
static void probe(int i, int f, Path *p) {
    uint8_t b[100], msg[192];
    while (p->outstanding && (p->outstanding == DEADLINE / INTERVAL ||
           now - p->probes[p->outstanding - 1].sent >= DEADLINE)) {
        p->outstanding--;
        p->loss = 0.8 * p->loss + 0.2;
    }
    memmove(p->probes + 1, p->probes, p->outstanding * sizeof(Challenge));
    p->outstanding++;
    p->probes[0].sent = now;
    p->misses++;
    p->probe = now + (p->misses >= 10 ? 5000 : INTERVAL);
    randombytes(p->probes[0].nonce, 32);
    if (now >= p->deadline && p->misses % 2) {
        // The receiving side may have no usable hint for this NATed peer.
        // Authenticate before requesting a return-path check. No stable ID.
        memcpy(b, "AXQ6", 4);
        memcpy(b + 4, p->probes[0].nonce, 32);
        randombytes(b + 36, 32);
        memcpy(msg, b, 68);
        memcpy(msg + 68, peers[i].key, 32);
        tag(b + 68, i, msg, 100);
        check_send(f, &p->endpoint, b, 100);
    } else if (!links[i].known || p->misses % 2) {
        memcpy(b, "AXP3", 4);
        memcpy(b + 4, p->probes[0].nonce, 32);
        check_send(f, &p->endpoint, b, 36);
    } else {
        memcpy(b, "AXH3", 4);
        memcpy(b + 4, host->instance, 16);
        p->seq++;
        for (int k = 0; k < 8; k++)
            b[27 - k] = (uint8_t)(p->seq >> (k * 8));
        memcpy(b + 28, p->probes[0].nonce, 32);
        size_t o = prefix(msg);
        memcpy(msg + o, links[i].boot, 16);
        memcpy(msg + o + 16, b, 60);
        tag(b + 60, i, msg, o + 76);
        check_send(f, &p->endpoint, b, 92);
    }
}
// Offline LAN discovery: send one authenticated request to every private on-link
// IPv4 broadcast address. Only peers can verify it; paths still need a fresh proof.
static void lan_seek(int fd, const uint8_t *b, size_t n) {
    struct ifaddrs *list;
    if (getifaddrs(&list)) return;
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET ||
            !(it->ifa_flags & IFF_UP) || (it->ifa_flags & IFF_LOOPBACK)) continue;
        struct sockaddr_in to = *(struct sockaddr_in *)it->ifa_addr;
        uint32_t mask = ((struct sockaddr_in *)it->ifa_netmask)->sin_addr.s_addr;
        if (!private_v4(ntohl(to.sin_addr.s_addr)) || !mask || mask == 0xffffffff) continue;
        to.sin_addr.s_addr |= ~mask;
        to.sin_port = htons(host->port);
        sendto(fd, (const char *)b, n, 0, (struct sockaddr *)&to, sizeof to);
    }
    freeifaddrs(list);
}
// Without a direct path, ask the local network: a peer there answers by probing the source.
static void seek(int i) {
    uint8_t b[100], msg[100];
    memcpy(b, "AXL1", 4);
    randombytes(b + 4, 64);
    memcpy(msg, b, 68);
    memcpy(msg + 68, peers[i].key, 32);
    tag(b + 68, i, msg, 100);
    lan_seek(udp[0], b, sizeof b);
}
void connect_tick(void) {
    if (now >= retry_hints) {
        for (int i = 0; i < npeers; i++) {
            if (i == self) continue;
            if (retry_hints && links[i].active < 0) {
                if (!links[i].known || !relay.up) {
                    printf("%s unreachable: no verified direct path or connected relay\n", peers[i].inner);
                    signal_retry();
                }
                if (udp[0] >= 0) seek(i);
            }
            try_hints(i);
        }
        retry_hints = now + LEASE;
    }
    mapping_tick();
    signal_paths();
    stun_tick();
    for (int i = 0; i < npeers; i++) {
        if (i == self) continue;
        select_path(i);
        Path *v4 = &links[i].paths[0];
        if (!v4->mapped && now >= v4->deadline && now < v4->expires) {
            // A departed LAN cannot recover by probing its private address.
            // Reuse the hints without waiting for the entire lease.
            int departed = now >= v4->probe && !usable_v4(ipbytes(&v4->endpoint));
            if (departed || (v4->misses >= 10 && another_hint(&peers[i], ipbytes(&v4->endpoint)))) {
                v4->expires = 0;
                try_hints(i);
            }
        }
        candidate_tick(i, links[i].active >= 0);
        for (int f = 0; f < 2; f++) {
            Path *p = &links[i].paths[f];
            if (now < p->expires && now >= p->probe) probe(i, f, p);
        }
    }
}
static void answer(int i, int f, Path *p, const uint8_t *nonce) {
    // Our measured NAT lifetime slows our probes, not the peer's. Bound
    // replies per normal interval even when the two cadences differ.
    if (now >= p->answer_until) {
        p->answer_until = now + INTERVAL;
        p->answers = 0;
    }
    if (p->answers >= 3) return;
    p->answers++;
    // A late joiner can wake a backed-off path. Only a verified round
    // trip may renew it. Leave a live path's measured cadence alone.
    if (now >= p->deadline && p->probe > now + INTERVAL)
        p->probe = now + INTERVAL;
    uint8_t msg[128], out[68];
    size_t o = prefix(msg);
    memcpy(msg + o, peers[i].key, 32);
    memcpy(msg + o + 32, nonce, 32);
    memcpy(out, "AXR3", 4);
    memcpy(out + 4, nonce, 32);
    tag(out + 36, i, msg, o + 64);
    check_send(f, &p->endpoint, out, sizeof out);
}
static void hint(int i, int f, Path *p, Addr *addr, const uint8_t *b) {
    if (now < p->next_hint || memcmp(links[i].boot, b + 4, 16))
        return;
    uint64_t seq = 0;
    for (int j = 0; j < 8; j++)
        seq = (seq << 8) | b[20 + j];
    if (seq <= p->received)
        return;
    p->next_hint = now + INTERVAL;
    uint8_t msg[192];
    size_t o = prefix(msg);
    memcpy(msg + o, host->instance, 16);
    memcpy(msg + o + 16, b, 60);
    if (!valid_tag(b + 60, i, msg, o + 76))
        return;
    p->received = seq;
    if (equal(addr, &p->endpoint)) {
        answer(i, f, p, b + 28);
        return;
    }
    // A new source port still needs a fresh, authenticated round trip.
    if (now < p->deadline)
        return;
    uint8_t challenge[36];
    memcpy(challenge, "AXP3", 4);
    randombytes(p->extra, 32);
    memcpy(challenge + 4, p->extra, 32);
    p->pending = *addr;
    p->pending_until = now + DEADLINE;
    send_udp(f, addr, challenge, sizeof challenge);
}
static void reply(int i, int f, Path *p, Addr *addr, const uint8_t *b, int alt) {
    int match = 0;
    if (alt) {
        if (now >= p->pending_until || now < p->deadline || !equal(addr, &p->pending) ||
            memcmp(b + 4, p->extra, 32)) return;
    } else {
        while (match < p->outstanding && memcmp(b + 4, p->probes[match].nonce, 32)) match++;
        if (match == p->outstanding || now - p->probes[match].sent >= DEADLINE) return;
    }
    uint8_t msg[128];
    size_t o = prefix(msg);
    memcpy(msg + o, peers[self].key, 32);
    memcpy(msg + o + 32, b + 4, 32);
    if (!valid_tag(b + 36, i, msg, o + 64))
        return;
    if (alt) {
        p->endpoint = *addr;
        printf("%s verified peer-reflexive port\n", peers[i].inner);
    } else {
        double sample = now - p->probes[match].sent;
        p->rtt = p->rtt ? 0.75 * p->rtt + 0.25 * sample : sample;
        for (int j = match + 1; j < p->outstanding; j++)
            p->loss = 0.8 * p->loss + 0.2;
        p->loss *= 0.8;
    }
    if (p->last.sa.sa_family && !equal(&p->last, addr))
        printf("%s verified endpoint change\n", peers[i].inner);
    p->last = *addr;
    // Retire the authenticated challenge and all older ones. A changed
    // endpoint must never inherit pending challenges from its predecessor.
    p->outstanding = alt ? 0 : match;
    p->misses = 0;
    p->pending_until = 0;
    int cadence = f || i != relay.peer ? INTERVAL : interval;
    p->deadline = now + cadence + 2 * INTERVAL;
    p->expires = now + LEASE;
    p->probe = p->probes[0].sent + cadence;
    select_path(i);
}
static void datagram(int f, Addr *a, uint8_t *b, size_t n) {
    if (!f && stun_receive(a, b, n)) return;
    if ((n == 32 || n == 33) && host->other && host->other(f, a, b, n)) return;
    if (!*port(a) || n < 4)
        return;
    int local = !f && n == 100 && !memcmp(b, "AXL1", 4);
    if (n == 100 && (local || !memcmp(b, "AXQ6", 4)) && valid_address(a)) {
        // Bound pre-authentication work across the whole group to the
        // normal probe budget, including requests with no matching tag.
        static int64_t window;
        static int remaining;
        if (now >= window) { window = now + INTERVAL; remaining = FAMILIES * npeers; }
        if (!remaining) return;
        remaining--;
        uint8_t msg[100];
        memcpy(msg, b, 68);
        memcpy(msg + 68, peers[self].key, 32);
        for (int i = 0; i < npeers; i++) {
            Path *p = &links[i].paths[f];
            if (i == self || now < p->next_hint || !valid_tag(b + 68, i, msg, sizeof msg)) continue;
            p->next_hint = now + INTERVAL;
            if (local) { // a peer on this network: probe its source like a signed hint
                uint8_t candidate[6];
                memcpy(candidate, ipbytes(a), 4);
                memcpy(candidate + 4, port(a), 2);
                if (links[i].active < 0 && usable_v4(candidate)) advertise(i, 0, candidate);
            } else if (now >= p->deadline && now >= p->pending_until) {
                uint8_t q[36] = "AXP3";
                randombytes(p->extra, 32);
                memcpy(q + 4, p->extra, 32);
                p->pending = *a;
                p->pending_until = now + DEADLINE;
                check_send(f, a, q, sizeof q);
            }
            return;
        }
        return;
    }
    int exact = -1;
    for (int i = 0; i < npeers; i++) {
        Path *p = &links[i].paths[f];
        if (now < p->expires && equal(a, &p->endpoint)) {
            exact = i;
            break;
        }
    }
    for (int i = 0; i < npeers; i++) {
        Path *p = &links[i].paths[f];
        if (now < p->pending_until && equal(a, &p->pending) &&
            n == 68 && !memcmp(b, "AXR3", 4) && (exact < 0 || exact == i)) {
            reply(i, f, p, a, b, 1);
            return;
        }
        if (now >= p->expires || !same_ip(a, &p->endpoint) || (exact >= 0 && exact != i))
            continue;
        if (n == 92 && !memcmp(b, "AXH3", 4))
            hint(i, f, p, a, b);
        else if (n == 68 && !memcmp(b, "AXR3", 4))
            reply(i, f, p, a, b, exact != i);
        else if (exact == i) {
            if (n == 36 && !memcmp(b, "AXP3", 4))
                answer(i, f, p, b + 4);
            // An AXIS message proves itself. Anything else needs a live path.
            else if ((b[0] >= 1 && b[0] <= 6) || now < p->deadline)
                host->receive(i, b, n);
        }
    }
}
void connect_read(int f) {
    for (int i = 0; i < 64; i++) {
        uint8_t b[2049];
        Addr a = {0};
        socklen_t size = sizeof a;
        ssize_t n = recvfrom(udp[f], b, sizeof b, 0, &a.sa, &size);
        if (n < 0) break;
        if (n && n <= 2048) datagram(f, &a, b, n);
    }
}
int connect_direct(int i, const void *data, size_t n) {
    Link *l = links + i;
    if (l->active < 0) return 0;
    Path *p = &l->paths[l->active];
    return now < p->deadline && now < p->expires && send_udp(l->active, &p->endpoint, data, n) ? 1 : -1;
}
int connect_send(int i, uint8_t *data, size_t n) {
    int sent = connect_direct(i, data, n);
    return sent ? sent : links[i].known && candidate_send(i, data, n);
}
double connect_rtt(int i) {
    const Link *l = links + i;
    return l->active < 0 ? -1 : l->paths[l->active].rtt;
}
void connect_relay(int peer, int up) { relay = (Relay){peer, up}; }
void connect_available(int i, const uint8_t *instance) {
    memcpy(links[i].boot, instance, 16);
    links[i].known = 1;
}
int connect_known(int i) { return links[i].known; }
void connect_exchange(int i, const uint8_t key[32]) {
    if (links[i].known) candidate_start(i, links[i].boot, key);
}
void connect_cadence(int ms) { interval = ms; }
void connect_peers(const Peer *list, int count, int me, const int *from) {
    candidate_close(); // ICE and TCP descriptors use the former places
    stun_reset();
    static Link saved[SLOTS];
    memcpy(saved, links, sizeof saved);
    memset(links, 0, sizeof links);
    peers = list, npeers = count, self = me;
    for (int i = 0; i < count; i++) {
        if (from && from[i] >= 0) links[i] = saved[from[i]];
        else links[i].active = -1;
        links[i].known = 0;
    }
    interval = INTERVAL;
    retry_hints = 0;
}
void connect_open(const ConnectHost *program, const Peer *list, int count, int me) {
    host = program;
    relay = (Relay){.peer = -1};
    connect_peers(list, count, me, NULL);
    for (int f = 0; f < FAMILIES; f++) {
        if (f && ipv4_only()) continue;
        Addr a = {0};
        a.sa.sa_family = family(f);
        *port(&a) = htons(host->port);
        int fd = member_udp(f), one = 1;
        if (fd < 0) continue;
        protect(fd, f);
        if (f) setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&one, sizeof one);
        else setsockopt(fd, SOL_SOCKET, SO_BROADCAST, (const char *)&one, sizeof one);
        if (bind(fd, &a.sa, addrsize(f))) socket_close(fd);
        else udp[f] = fd;
    }
    ice_init();
}
void connect_close(void) {
    if (!host) return;
    stun_reset();
    candidate_close();
    mapping_close();
    if (started && now > started) {
        double hour = 3600000.0 / (now - started);
        printf("UDP path checks sent %llu packets %llu payload bytes, %.0f packets %.0f bytes per hour estimated\n",
               (unsigned long long)packets, (unsigned long long)bytes, packets * hour, bytes * hour);
    }
    for (int f = 0; f < FAMILIES; f++) {
        if (udp[f] >= 0) socket_close(udp[f]);
        udp[f] = -1;
    }
    axis_wipe(links, sizeof links);
    started = packets = bytes = npeers = 0;
    peers = NULL;
    host = NULL;
}
