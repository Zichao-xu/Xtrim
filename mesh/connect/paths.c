// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// Every path to a peer over the shared outer sockets: probed, proved by the pair, and the best one kept.
#if defined(__APPLE__) && !defined(__APPLE_USE_RFC_3542)
#define __APPLE_USE_RFC_3542
#endif
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "paths.h"
#include "path_udp.h"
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
enum { INTERVAL = RETRY_MS, LEASE = PATH_LEASE_MS, DEADLINE = PATH_CHECK_MS, BACKOFF_AFTER = 10 };
static int check_send(int, Addr *, const void *, size_t);
static void match_tick(void);
static void dial_tick(void);
static void dial_reset(void);
static void match_close(void);
#include "path_size.h"
typedef struct {
    uint8_t nonce[32];
    int64_t sent;
} Challenge;
typedef struct {
    Addr endpoint, pending, last;
    // Keep one challenge per cadence inside the existing path deadline.
    Challenge probes[2 * DEADLINE / INTERVAL];
    uint8_t extra[32], echo[32];
    int64_t expires, deadline, probe, answer_until, next_hint, pending_until;
    int64_t proved, moved_probe;
    uint64_t received, seq;
    int mapped, outstanding, answers, misses, cursor, pending_echo, pending_map;
    WireSize wire;
    double rtt, loss;
} Path;
typedef struct {
    int known, active;
    int64_t last_demand, retry_lan;
    uint8_t offered[OFFERED][6]; // from its own encrypted offers, newest last
    int offers;
    uint8_t scattered[OBSERVERS][4]; // its addresses, where every destination gets another port, newest last
    int addresses;
    int64_t offered_at, guess, guess_until, scattered_at, appointed;
    int counting; // its offers are appointments
    int windows; // of guesses since it was last reached
    unsigned guesses, tried;
    uint8_t tcp_address[4], tcp_offered[OBSERVERS][6]; // of a member without UDP, and for one
    int tcp_offers;
    int64_t tcp_offered_at;
    uint16_t origin;
    int64_t tcp_proved;
    Addr tcp_pair; // moves with the authenticated identity on roster edits
    uint8_t boot[16];
    Path paths[FAMILIES];
} Link;
static Link links[SLOTS];
static int64_t started, retry_hints;
static uint64_t packets, bytes;
static int interval = INTERVAL; // toward the relay peer
static int network_changed, pktinfo[FAMILIES];
#ifdef AXIS_PACKET_FLOW
static int64_t next_interfaces;
#endif

int protect(int fd, int f) {
    return !host || !host->protect || host->protect(fd, f);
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
static int pinned_socket(Addr *a);
static int matched_socket(const Addr *a);
static int has_source(int f, const Addr *a) {
    return f ? !IN6_IS_ADDR_UNSPECIFIED(&a->local6) : a->local.s_addr != 0;
}
int send_udp(int f, Addr *a, const void *data, size_t len) {
    if (udp[f] < 0) return 0;
    if (!f && a->auxiliary > 1) return sendto(matched_socket(a), data, len, 0, &a->sa, addrsize(0)) == (int)len;
    if (!f && a->link && host->primary_link) {
        int fd = pinned_socket(a);
        return fd >= 0 && sendto(fd, data, len, 0, &a->sa, addrsize(0)) == (int)len;
    }
    if (has_source(f,a)) return send_from(f,udp[f],a,data,len);
    return sendto(udp[f], data, len, 0, &a->sa, addrsize(f)) == (int)len;
}
static int check_send(int f, Addr *a, const void *b, size_t n) {
    if (!started) started = now;
    if (!send_udp(f, a, b, n)) return 0;
    packets++;
    bytes += n;
    return 1;
}
// Every member's window can wait here between two polls, and so can a burst of one member's
// traffic. What does not fit is lost, together with the path checks behind it. A Linux system
// limit can be smaller than this: a root service may exceed it, as the engine does.
void receive_capacity(int fd, int bytes) {
    int current = 0;
    socklen_t len = sizeof current;
    if (!getsockopt(fd, SOL_SOCKET, SO_RCVBUF, (char *)&current, &len) && current >= bytes) return;
#ifdef __linux__
    if (!setsockopt(fd, SOL_SOCKET, SO_RCVBUFFORCE, &bytes, sizeof bytes)) return;
#endif
    if (setsockopt(fd, SOL_SOCKET, SO_RCVBUF, (const char *)&bytes, sizeof bytes) ||
        getsockopt(fd, SOL_SOCKET, SO_RCVBUF, (char *)&current, &len) || current < bytes)
        fprintf(stderr, "Xtrim: UDP receive buffer below full roster budget\n");
}
void receive_space(int fd) { receive_capacity(fd, (SLOTS - 1) * WINDOW * AXIS_HS1_LEN); }
// A data socket carries both bursts of records and the proofs that keep
// the path alive. Keep the roster reservation if the OS refuses more.
static void data_space(int fd) {
    if (host->receive_bytes > 0) receive_capacity(fd,host->receive_bytes);
}
int member_udp(int f) {
    int fd = nonblock(socket(family(f), SOCK_DGRAM, 0));
    if (fd >= 0) receive_space(fd);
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
static void answer(int i, int f, Path *p, Addr *to, const uint8_t *nonce);
static void send_answer(int i, int f, Addr *to, const uint8_t *nonce);
void candidate_stream_proved(int i, const Addr *pair) {
    links[i].tcp_pair = *pair;
    links[i].tcp_proved = now;
}
int candidate_verified_v4(int i, Addr *pair) {
    if (i < 0 || i >= npeers || i == self || !pair) return 0;
    Path *p = links[i].paths;
    if (links[i].tcp_proved > p->proved) {
        *pair = links[i].tcp_pair;
        return 1;
    }
    if (!p->proved || !p->last.local.s_addr || !valid_address(&p->last)) return 0;
    *pair = p->last;
    return 1;
}
int connect_private_history(int i) {
    Addr a;
    return candidate_verified_v4(i,&a) && private_v4(ntohl(a.local.s_addr)) &&
        private_v4(ntohl(a.v4.sin_addr.s_addr));
}
#include "uplinks.h"
static void select_path(int i) {
    Link *l = links + i;
    int best = -1;
    double score[2] = {-1, -1};
    for (int f = 0; f < 2; f++) {
        Path *p = l->paths + f;
        choose_uplink(i,f,p);
        if (now >= p->deadline || now >= p->expires)
            continue;
        // Charge a miss at the normal retry cadence. Counting a full
        // second made two lost checks outweigh the handover margin.
        score[f] = p->rtt + INTERVAL * p->loss;
        if (best < 0 || score[f] < score[best])
            best = f;
    }
    // A live path can lose to fresher evidence, never to the old score
    // of a path we just left for missing its probes. Re-evaluating the
    // same observations must give the same choice.
    if (l->active >= 0 && score[0] >= 0 && score[1] >= 0) {
        int active = l->active, other = 1-active;
        Path *current=l->paths+active, *candidate=l->paths+other;
        if (overdue(candidate,1) || candidate->proved < current->proved) best = active;
        else if (overdue(current,1)) best = stalled(current) ? other : active;
        else if (score[active] < score[other]+ACTIVE_INTERVAL) best = active;
    }
    if (best == l->active)
        return;
    if (l->active >= 0 && best >= 0) {
        Path *old = l->paths+l->active;
        printf("%s family decision: %s, proof age %lld ms, RTT %.1f to %.1f ms\n",
               peers[i].inner, score[l->active]<0 ? "expired" : stalled(old) ? "stalled" : "quality",
               (long long)(now-old->proved), old->rtt, l->paths[best].rtt);
    }
    if (l->active == 0 && l->paths[0].mapped && now >= l->paths[0].deadline) {
        puts("mapped path withdrawn");
        l->paths[0].mapped = 0;
        l->paths[0].expires = 0;
        if (relay.up && host->withdrawn) host->withdrawn(i);
    }
    l->active = best;
    const char *ip = peers[i].inner;
    if (best < 0) {
        // An upstream router can change addresses without a local interface
        // event. Begin discovery on the first loss of the last direct path.
        if (!l->known || !relay.up) signal_retry();
        printf("%s %s\n", ip, relay.up ? "relay" : "waiting");
    } else
        printf("%s IPv%d %.2f ms %sdirect\n", ip, best ? 6 : 4, l->paths[best].rtt, l->paths[best].mapped ? "mapped " : "");
}
static size_t prefix(uint8_t *out) {
    memcpy(out, host->context, sizeof host->context);
    return sizeof host->context;
}
static void challenge_source(int f, Path *p, Addr *addr, const uint8_t *nonce, int mapped);
static int propose(int i, int f, Addr a, int mapped) {
    if (!*port(&a) || !valid_address(&a) || udp[f] < 0) return 0;
    if (!f && inner_address(&a)) return 0;
    for (int j = 0; j < npeers; j++) {
        Path *other = &links[j].paths[f];
        if (i != j && other->deadline > now && other->expires > now && equal(&a, &other->endpoint))
            return 0;
    }
    Path *p = &links[i].paths[f];
    if (now < p->deadline && now < p->expires) {
        // A hint is allowed to race the current path, never to evict it.
        if (!equal(&a, &p->endpoint) && now >= p->pending_until)
            challenge_source(f, p, &a, NULL, mapped);
        return 1;
    }
    if (!equal(&a, &p->endpoint) || now >= p->expires) {
        p->endpoint = a;
        // The separate return-path challenge can still win this race.
        p->deadline = p->probe = p->outstanding = p->misses = 0;
        p->rtt = p->loss = 0;
    }
    p->mapped = mapped;
    p->expires = now + LEASE;
    select_path(i);
    return 1;
}
int connect_familiar_v4(int i, const uint8_t endpoint[6]) {
    if (i < 0 || i >= npeers || i == self) return 0;
    Addr a = {.v4.sin_family=AF_INET};
    memcpy(ipbytes(&a), endpoint, 4);
    memcpy(port(&a), endpoint+4, 2);
    if (!valid_address(&a) || !*port(&a) || inner_address(&a)) return 0;
    if (equal(&a, &links[i].paths[0].last) ||
        (links[i].tcp_proved && equal(&a,&links[i].tcp_pair))) return 1;
    if (ntohs(*port(&a)) != peers[i].port) return 0;
    for (int j=0; j<ALTERNATES; j++)
        if (!memcmp(peers[i].v4[j], endpoint, 4)) return 1;
    return 0;
}
void connect_suggest(int i, int f, const uint8_t *data, int mapped) {
    if (i < 0 || i >= npeers || i == self || f < 0 || f >= FAMILIES ||
        (!f && !usable_v4(data) && !(connect_familiar_v4(i,data) && peer_v4(data,host->protect)))) return;
    Addr a = {0};
    a.sa.sa_family = family(f);
    int len = f ? 16 : 4;
    memcpy(ipbytes(&a), data, len);
    memcpy(port(&a), data + len, 2);
    if (f && !global_v6(data) &&
        (!(equal(&a,&links[i].paths[1].last) ||
           (!memcmp(peers[i].v6,data,16) && ntohs(*port(&a)) == peers[i].port)) ||
         !member_v6(&a))) return;
    propose(i, f, a, !f && mapped);
}
// A member behind a provider's address pool offers several. Keep what is being tried.
void connect_offered(int i, const uint8_t endpoint[6]) {
    Link *l = &links[i];
    int j = 0, known = l->offers && !memcmp(l->offered[l->offers-1], endpoint, 6);
    int appointed = l->scattered_at && now < l->scattered_at + RETRY_MS &&
        !memcmp(l->scattered[l->addresses-1], endpoint, 4);
    if (appointed != l->counting) l->offers = 0; // of the other kind
    l->counting = appointed;
    while (j < l->offers && memcmp(l->offered[j], endpoint, 6)) j++;
    if (j < l->offers) memmove(l->offered[j], l->offered[j+1], (--l->offers - j) * 6);
    else {
        if (l->offers == OFFERED) memmove(l->offered[0], l->offered[1], --l->offers * 6);
        printf("%s offers %d.%d.%d.%d:%d\n", peers[i].inner, endpoint[0], endpoint[1], endpoint[2], endpoint[3],
               endpoint[4] << 8 | endpoint[5]);
    }
    memcpy(l->offered[l->offers++], endpoint, 6);
    l->offered_at = now;
    if (appointed) {
        if (!known) l->appointed = now, signal_hurry(i); // both brokers bring the same one
        return;
    }
    Path *p = &l->paths[0];
    for (j = 0; now < p->expires && j < l->offers - 1; j++)
        if (!memcmp(ipbytes(&p->endpoint), l->offered[j], 4) && !memcmp(port(&p->endpoint), l->offered[j]+4, 2)) return;
    connect_suggest(i, 0, endpoint, 0);
}
int connect_keeps_port(int i) { return links[i].offers > 0; }
void connect_remember(int i, int f, const Addr *endpoint) {
    if (i < 0 || i >= npeers || i == self || f < 0 || f >= FAMILIES || !endpoint ||
        endpoint->sa.sa_family != family(f) || !valid_address(endpoint)) return;
    Path *p = &links[i].paths[f];
    if (!p->last.sa.sa_family) p->last = *endpoint;
}
// A relay suggestion never gains permission to cross private subnets
// just because it was pending when the uplink changed.
static int retry_endpoint(int i, int f, Path *p) {
    Addr *a = &p->endpoint;
    if (f) return member_v6(a);
    uint8_t ep[6];
    memcpy(ep,ipbytes(a),4);
    memcpy(ep+4,port(a),2);
    if (!connect_familiar_v4(i,ep)) return usable_v4(ep);
    return a->link && host->uplinks ? peer_from_v4(ep,a->local) : peer_v4(ep,host->protect);
}
// The most recently proved address pair comes first. A TCP proof only
// supplies a UDP hint at the signed service port, never a UDP proof.
static void try_hint(int i, int f, Path *p) {
    const Peer *peer = peers + i;
    Link *l = links+i;
    int stream = !f && l->tcp_proved && !equal(&p->last,&l->tcp_pair);
    int offers = f ? 0 : l->offers, slots = 1 + stream + (f ? 1 : ALTERNATES) + offers;
    for (int j = 0; j < slots; j++) {
        int slot = p->cursor % slots;
        p->cursor = (slot + 1) % slots;
        Addr a = {0};
        if (slot >= slots - offers) {
            const uint8_t *e = l->offered[slot - slots + offers];
            a.sa.sa_family = AF_INET;
            memcpy(ipbytes(&a), e, 4);
            memcpy(port(&a), e + 4, 2);
            if ((now >= p->expires || !equal(&a, &p->endpoint)) && usable_v4(e) && propose(i, f, a, 0)) return;
            continue;
        }
        if (slot <= stream) {
            a = stream && slot == (l->tcp_proved > p->proved ? 0 : 1) ? l->tcp_pair : p->last;
            if (!a.sa.sa_family) continue;
            // A previous local source is evidence for the private stream,
            // never an instruction to pin new UDP traffic after a move.
            memset(&a.local6,0,sizeof a.local6);
        } else {
            a.sa.sa_family = family(f);
            memcpy(ipbytes(&a), f ? peer->v6 : peer->v4[slot-1-stream], f ? 16 : 4);
            *port(&a) = htons(peer->port);
        }
        if (now < p->expires && equal(&a, &p->endpoint)) continue;
        const uint8_t *ip = ipbytes(&a);
        if (f ? !member_v6(&a) : !peer_v4(ip,host->protect)) continue;
        if (propose(i, f, a, 0)) return;
    }
}
static void retry_source(int f, Path *p) {
    if (!f && p->endpoint.auxiliary > 1) return; // reachable through that socket alone
    // A second NIC need not have a route to this peer. Keep the last
    // usable source while the other interfaces run their own checks.
    // scan_uplinks drops vanished addresses. No proof is extended here.
    if (host->uplinks && p->endpoint.link && local_source(f,&p->endpoint)) return;
    memset(&p->endpoint.local6,0,sizeof p->endpoint.local6);
    p->endpoint.link = 0;
    p->endpoint.auxiliary = 0;
}
static void probe(int i, int f, Path *p, int moved) {
    uint8_t b[100], msg[192];
    while (p->outstanding && (p->outstanding == 2 * DEADLINE / INTERVAL ||
           now - p->probes[p->outstanding - 1].sent >= DEADLINE)) {
        p->outstanding--;
        p->loss = 0.8 * p->loss + 0.2;
        if (now < p->deadline) size_loss(&p->wire);
    }
    memmove(p->probes + 1, p->probes, p->outstanding * sizeof(Challenge));
    p->outstanding++;
    p->probes[0].sent = now;
    p->moved_probe = moved ? now : 0;
    p->misses++;
    p->probe = now + (p->misses >= BACKOFF_AFTER ? 5000 : now < p->deadline ? ACTIVE_INTERVAL : INTERVAL);
    randombytes(p->probes[0].nonce, 32);
    if (moved || (now >= p->deadline && p->misses % 2)) {
        // The receiving side may have no usable hint for this NATed peer.
        // Authenticate before requesting a return-path check. No stable ID.
        // Take turns with the plain check: up to v66 a peer whose own checks
        // still succeed ignores this request, and only answers the other.
        tagged_probe(i, f, &p->endpoint, p->probes[0].nonce, 0);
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
// A paired member supplied its own address. Send just one authenticated
// return check, never replace a working route or cache an unproved hint.
void connect_recheck_private(int i, const uint8_t ip[4]) {
    if (!connect_private_history(i) || udp[0] < 0 || links[i].active >= 0) return;
    Addr a = {.v4.sin_family=AF_INET};
    memcpy(ipbytes(&a),ip,4);
    *port(&a) = htons(peers[i].port);
    if (peers[i].port < 1024 || !private_v4(ntohl(a.v4.sin_addr.s_addr)) ||
        !peer_v4(ip,host->protect) || inner_address(&a)) return;
    Path *p = links[i].paths;
    if (propose(i,0,a,0) && equal(&p->endpoint,&a) && now >= p->deadline) {
        retry_source(0,p);
        probe(i,0,p,1);
        if (p->probe < now + DEADLINE) p->probe = now + DEADLINE;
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
void connect_network_changed(void) {
    // Consume once on the next tick, with the poll loop's current clock.
    network_changed = 1;
}
// A silent outage has no interface event. The first local request can
// shorten an idle backoff, but never exceed the normal probe cadence.
// Do not re-arm other members, renew a proof or replay the request.
void connect_demand(int i) {
    if (i < 0 || i >= npeers || i == self) return;
    Link *l = &links[i];
    if (l->active >= 0 || (l->last_demand && now - l->last_demand < INTERVAL)) return;
    for (int f = 0; f < FAMILIES; f++) {
        Path *p = &l->paths[f];
        if (udp[f] < 0 || (!p->proved && (f || !connect_alternate_ready(i)))) continue;
        int stream = !f && l->tcp_proved > p->proved;
        Addr *latest = stream ? &l->tcp_pair : &p->last;
        int first = (stream ? l->tcp_proved : p->proved) > l->last_demand;
        int64_t due = p->outstanding ? p->probes[0].sent + INTERVAL : now;
        if (due < now) due = now;
        if (now >= p->expires || (first && p->probe && !equal(&p->endpoint,latest))) {
            // The peer lease and the shared hint rotation can be out of phase.
            p->cursor = 0;
            try_hint(i, f, p);
            if (now >= p->expires) continue;
        }
        // Try the last proven tuple once before resuming normal rotation.
        // Keep this candidate long enough for its reply, never extend the proof.
        if (first && equal(&p->endpoint,latest)) p->misses = 0;
        if (p->expires < due + DEADLINE) p->expires = due + DEADLINE;
        if (p->probe > due) p->probe = due;
    }
    l->last_demand = now;
}
static void refresh_paths(int i) {
    // A remote alternative on a single-socket provider belongs to the
    // previous OS route. Require fresh reciprocal checks after a handoff.
    if (!host->uplinks) memset(occupied[i],0,sizeof occupied[i]);
    for (int f = 0; f < FAMILIES; f++) {
        Path *p = &links[i].paths[f];
        size_clear(i, f, &p->wire);
        // One physical handoff may report route, address and link changes
        // in separate polls. A removed source has already lost its proofs
        // in scan_uplinks. Keep the fresh challenge on an unchanged tuple.
        if (p->outstanding && p->moved_probe && now < p->moved_probe+INTERVAL &&
            now < p->expires && retry_endpoint(i,f,p)) continue;
        // A notice received by this same poll may be our only new address.
        int untried = !p->probe && !p->outstanding && now < p->expires;
        p->cursor = p->misses = p->outstanding = 0;
        p->probe = 0;
        // Keep a still usable path carrying traffic while rechecking it.
        if ((!untried && now >= p->deadline) || !retry_endpoint(i,f,p))
            p->deadline = p->expires = 0;
    }
    select_path(i);
}
void connect_tick(void) {
    int moved = network_changed;
#ifdef AXIS_PACKET_FLOW
    // Embedded hosts may not forward network notifications. Reuse the
    // existing member notice cadence, without waking an idle provider.
    if (moved || now >= next_interfaces) {
        if (scan_uplinks() && next_interfaces) moved = 1;
        next_interfaces = now + NOTICE_MS;
    }
#endif
    if (moved) {
        network_changed = 0;
        dial_reset();
        for (int f=0; f<FAMILIES; f++)
            for (int k=0; k<uplink_count[f]; k++) uplinks[f][k].refused = uplinks[f][k].refusals = 0;
        interval = INTERVAL;
        connect_witness(NULL);
        stun_reset();
        candidate_refresh();
    }
    if (moved || now >= retry_hints) {
#ifndef AXIS_PACKET_FLOW
        scan_uplinks();
#endif
        for (int i = 0; i < npeers; i++) {
            if (i == self) continue;
            if (moved) refresh_paths(i);
            if (!connect_reachable(i)) {
                if (!links[i].known || !relay.up) {
                    printf("%s unreachable: no verified direct path or connected relay, %s\n", peers[i].inner, signal_reason(i));
                    signal_retry();
                }
                if (udp[0] >= 0) {
                    seek(i);
                    if (moved || !retry_hints) links[i].retry_lan = now + DEADLINE;
                }
            }
            for (int f = 0; f < FAMILIES; f++) {
                Path *p = &links[i].paths[f];
                if (udp[f] >= 0 && now >= p->expires) try_hint(i, f, p);
                seed_uplinks(i,f,p);
            }
        }
        retry_hints = now + LEASE;
    }
    mapping_tick();
    signal_paths(moved);
    stun_tick();
    match_tick();
    dial_tick();
    candidate_poll();
    for (int i = 0; i < npeers; i++) {
        if (i == self) continue;
        select_path(i);
        // The other application may not yet have bound its socket when
        // we broadcast at startup. Retry once, then use the normal lease.
        if (links[i].retry_lan && now >= links[i].retry_lan) {
            links[i].retry_lan = 0;
            if (udp[0] >= 0 && !connect_reachable(i)) seek(i);
        }
        for (int f=0; f<FAMILIES; f++) maintain_uplinks(i,f,&links[i].paths[f],moved);
        candidate_tick(i, links[i].active >= 0);
        for (int f = 0; f < FAMILIES; f++) {
            Path *p = &links[i].paths[f];
            if (size_retry(&p->wire) && now < p->deadline && now < p->expires)
                size_test(i, f, &p->endpoint, &p->wire, p->wire.trial, p->rtt);
            // A one-off introduction can arrive just before the previous
            // route expires. If the parallel check was lost, retry that hint
            // through the normal probe scheduler, never as a proved route.
            if (p->pending_until && !p->pending_echo && now >= p->pending_until &&
                now >= p->deadline) {
                if (now < p->pending_until - DEADLINE + LEASE &&
                    (f ? member_v6(&p->pending) : usable_v4(ipbytes(&p->pending))))
                    propose(i, f, p->pending, p->pending_map);
                p->pending_until = 0;
            }
            if (now >= p->expires || now < p->probe) continue;
            // Apply eligibility checks to the source we will actually send from.
            if (now >= p->deadline) retry_source(f,p);
            if (!p->mapped && now >= p->deadline && !retry_endpoint(i,f,p)) {
                p->expires = 0;
                try_hint(i, f, p);
                if (now >= p->expires) continue;
            }
            // Search only on a probe tick, before sending. A reply to the
            // last probe keeps its window even when there is another hint.
            // Several offered addresses get one check window each: only one of them is ours to reach.
            int patience = !f && links[i].offers > 1 ? DEADLINE / INTERVAL : BACKOFF_AFTER;
            if (!p->mapped && p->misses + 1 >= patience && now >= p->deadline && p->endpoint.auxiliary < 2) try_hint(i, f, p);
            probe(i, f, p, moved);
        }
    }
}
static void answer(int i, int f, Path *p, Addr *to, const uint8_t *nonce) {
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
    send_answer(i,f,to,nonce);
}
static void send_answer(int i, int f, Addr *to, const uint8_t *nonce) {
    uint8_t msg[128], out[68];
    size_t o = prefix(msg);
    memcpy(msg + o, peers[i].key, 32);
    memcpy(msg + o + 32, nonce, 32);
    memcpy(out, "AXR3", 4);
    memcpy(out + 4, nonce, 32);
    tag(out + 36, i, msg, o + 64);
    check_send(f, to, out, sizeof out);
}
// An authenticated request from a new address is only a lead. Challenge
// that source without disturbing the old path. Echo its original nonce
// only after the return trip, so both directions finish in two round trips.
static void challenge_source(int f, Path *p, Addr *addr, const uint8_t *nonce, int mapped) {
    uint8_t challenge[36] = "AXP3";
    randombytes(p->extra, 32);
    memcpy(challenge + 4, p->extra, 32);
    p->pending_echo = nonce != NULL;
    p->pending_map = mapped;
    if (nonce) memcpy(p->echo, nonce, 32);
    p->pending = *addr;
    p->pending_until = now + DEADLINE;
    check_send(f, addr, challenge, sizeof challenge);
}
static void check_source(int i, int f, Path *p, Addr *addr, const uint8_t *nonce) {
    if (equal(addr, &p->endpoint) && now < p->deadline && now < p->expires) {
        answer(i, f, p, addr, nonce);
        return;
    }
    if (now < p->pending_until && equal(addr, &p->pending)) {
        if (!p->pending_echo) {
            memcpy(p->echo, nonce, 32);
            p->pending_echo = 1;
        }
        return;
    }
    // A tagged request can arrive over a routed private network. Only
    // unsolicited hints require an on-link subnet, not this return probe.
    if (!f && inner_address(addr)) return;
    challenge_source(f, p, addr, nonce, 0);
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
    check_source(i, f, p, addr, b + 28);
}
static void reply(int i, int f, Path *p, Addr *addr, const uint8_t *b, int alt) {
    int match = 0;
    if (alt) {
        if (now >= p->pending_until || !equal(addr, &p->pending) ||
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
    int same = same_route(&p->endpoint, addr) && now < p->deadline && now < p->expires;
    if (!same) size_clear(i, f, &p->wire);
    else if (!alt && match + 1 < p->outstanding) size_loss(&p->wire);
    if (alt) {
        if (!equal(&p->endpoint, addr)) p->mapped = p->pending_map;
        // The return trip has completed. A rapid move back to the previous
        // network must be able to start its own check inside this interval.
        p->next_hint = 0;
        p->endpoint = *addr;
        p->rtt = now - (p->pending_until - DEADLINE);
        p->loss = 0;
        printf("%s verified peer-reflexive port\n", peers[i].inner);
    } else {
        double sample = now - p->probes[match].sent;
        p->rtt = p->rtt ? 0.75 * p->rtt + 0.25 * sample : sample;
        for (int j = match + 1; j < p->outstanding; j++)
            p->loss = 0.8 * p->loss + 0.2;
        p->loss *= 0.8;
    }
    // Only a verified response can pin the source for subsequent data.
    if (f) p->endpoint.local6 = addr->local6;
    else p->endpoint.local = addr->local;
    p->endpoint.link = addr->link;
    p->endpoint.auxiliary = addr->auxiliary;
    if (!equal(&p->last, addr)) {
        if (p->last.sa.sa_family) printf("%s verified endpoint change\n", peers[i].inner);
        p->last = *addr;
        p->last.link = 0;
        p->last.auxiliary = 0;
        if (host->verified) host->verified(i, f, addr);
    }
    // Retire the authenticated challenge and all older ones. A changed
    // endpoint must never inherit pending challenges from its predecessor.
    p->outstanding = alt ? 0 : match;
    if (!f) p->last.local = addr->local;
    p->misses = 0;
    p->proved = now;
    if (recent[i] && recent[i]->family == f) recent[i]->count = 0;
    // A late reply from the old route must not cancel proof of the new one.
    if (alt) {
        p->pending_until = 0;
        // Complete this authenticated return trip exactly once. The old
        // route may already have used every ordinary reply in its window.
        // Only a fresh challenge and its matching proof reach this point.
        if (p->pending_echo) send_answer(i,f,addr,p->echo);
        p->pending_echo = 0;
    }
    int cadence = f || i != relay.peer ? INTERVAL : interval;
    p->deadline = now + cadence + 2 * INTERVAL;
    p->expires = now + LEASE;
    p->probe = (alt ? now : p->probes[0].sent) + (cadence == INTERVAL ? ACTIVE_INTERVAL : cadence);
    select_path(i);
}
static void datagram(int f, Addr *a, uint8_t *b, size_t n) {
    if (!f && stun_receive(a, b, n)) return;
    if ((n == 32 || n == 33) && host->other && host->other(f, a, b, n)) return;
    if (!*port(a) || n < 4)
        return;
    int local = !f && n == 100 && !memcmp(b, "AXL1", 4);
    int parallel = n == 100 && !memcmp(b, "AXQ7", 4);
    if (n == 100 && (local || parallel || !memcmp(b, "AXQ6", 4)) && valid_address(a)) {
        // Bound pre-authentication work across the whole group to the
        // normal probe budget, including requests with no matching tag.
        static int64_t window;
        static int remaining;
        if (now >= window) { window = now + INTERVAL; remaining = (FAMILIES + uplink_count[0] + uplink_count[1]) * npeers; }
        if (!remaining) return;
        remaining--;
        uint8_t msg[100];
        memcpy(msg, b, 68);
        memcpy(msg + 68, peers[self].key, 32);
        for (int i = 0; i < npeers; i++) {
            Path *p = &links[i].paths[f];
            if (i == self || (local && links[i].active >= 0)) continue;
            // A default-route change can precede the old address going
            // away. A recheck on that still-live route already has its
            // own reply limit. Do not spend the new-source opportunity.
            int current = !local && !parallel && now < p->deadline && now < p->expires &&
                          equal(a,&p->endpoint);
            if ((!parallel && !current && now < p->next_hint) ||
                !valid_tag(b + 68, i, msg, sizeof msg)) continue;
            if (parallel) {
                offered_uplink(i,f,p,a,b+4);
                return;
            }
            if (!current) p->next_hint = now + INTERVAL;
            if (local) { // a peer on this network: probe its source like a signed hint
                uint8_t candidate[6];
                memcpy(candidate, ipbytes(a), 4);
                memcpy(candidate + 4, port(a), 2);
                connect_suggest(i, 0, candidate, 0);
            } else check_source(i, f, p, a, b + 4);
            return;
        }
        return;
    }
    int exact = -1, live = -1, pending = -1;
    for (int i = 0; i < npeers; i++) {
        Path *p = &links[i].paths[f];
        if (now < p->expires && equal(a, &p->endpoint)) {
            if (now < p->deadline) { live = exact = i; break; }
            if (exact < 0 || p->proved > links[exact].paths[f].proved) exact = i;
        }
        if (now < p->pending_until && equal(a, &p->pending)) pending = i;
    }
    if (live < 0 || !same_route(&links[live].paths[f].endpoint,a)) {
        if (uplink_input(f,a,b,n)) return;
        if (b[0]=='X' && b[1]=='M') return;
    }
    if (b[0] == 'X' && b[1] == 'M') {
        if (live >= 0 && !size_control(live, f, a, &links[live].paths[f].wire, b, n))
            receive_half(live, f, b, n);
        return;
    }
    if (n == 36 && !memcmp(b, "AXP3", 4)) {
        // A plain return check contains no peer ID. Send at most one answer.
        // A live proof wins, then an in-flight challenge, then recent history.
        int i = live < 0 && pending >= 0 ? pending : exact;
        if (i >= 0) answer(i, f, &links[i].paths[f], a, b + 4);
        return;
    }
    // An address can be reassigned. A stale hint must not claim another
    // member's authenticated reply. Match its outstanding nonce and key.
    if (n == 68 && !memcmp(b, "AXR3", 4)) {
        for (int i = 0; i < npeers; i++) {
            if (live >= 0 && i != live) continue;
            Path *p = &links[i].paths[f];
            if (now < p->pending_until && equal(a, &p->pending) && !memcmp(b + 4, p->extra, 32)) {
                reply(i, f, p, a, b, 1);
                return;
            }
            if (now < p->expires && equal(a, &p->endpoint)) reply(i, f, p, a, b, 0);
        }
        return;
    }
    for (int i = 0; i < npeers; i++) {
        Path *p = &links[i].paths[f];
        if (now >= p->expires || !same_ip(a, &p->endpoint) || (exact >= 0 && exact != i))
            continue;
        if (n == 92 && !memcmp(b, "AXH3", 4))
            hint(i, f, p, a, b);
        else if (exact == i) {
            // An AXIS message proves itself. Anything else needs a live path.
            if ((b[0] >= 1 && b[0] <= 6) || now < p->deadline)
                host->receive(i, b, n);
        }
    }
}
static void read_socket(int f, int fd, unsigned link) {
    for (int i = 0; i < 64; i++) {
        uint8_t b[2049];
        Addr a = {0};
        socklen_t size = sizeof a;
        ssize_t n = pktinfo[f] ? receive_udp(f,fd,&a,b,sizeof b)
                                  : recvfrom(fd, b, sizeof b, 0, &a.sa, &size);
        if (n < 0) break;
        if (link && a.link && link != a.link) continue;
        if (link) { a.link = link; a.auxiliary = 1; }
        // A routed packet can reach an address owned by another NIC.
        // Keep that destination as our reply source but do not force its
        // ingress interface to own the address on subsequent route scans.
        else if (a.link && !local_source(f,&a)) a.link = 0;
        if (n && n <= 2048) datagram(f, &a, b, n);
    }
}
#include "port_match.h"
#include "tcp_match.h"
static void read_matched(int slot) {
    for (int i = 0; i < 64 && matched[slot].used; i++) {
        uint8_t b[2049];
        Addr a = {0};
        socklen_t size = addrsize(0);
        ssize_t n = recvfrom(matched[slot].fd, (char *)b, sizeof b, 0, &a.sa, &size);
        if (n < 0) break;
        a.auxiliary = MATCHED + slot;
        if (n && n <= 2048) datagram(0, &a, b, n);
    }
}
void connect_read(int f) { read_socket(f,udp[f],0); }
int connect_watches(struct pollfd *out) {
    int n=0;
    for (int k=0; k<uplink_count[0]; k++)
        if (uplinks[0][k].fd >= 0) out[n++] = (struct pollfd){uplinks[0][k].fd,POLLIN,0};
    for (int k=0; k<SLOTS; k++)
        if (matched[k].used) out[n++] = (struct pollfd){matched[k].fd,POLLIN,0};
    return n;
}
void connect_ready(struct pollfd *in, int count) {
    for (int j=0; j<count; j++) {
        if (!(in[j].revents & POLLIN)) continue;
        for (int k=0; k<uplink_count[0]; k++)
            if (uplinks[0][k].fd == (int)in[j].fd)
                read_socket(0,uplinks[0][k].fd,uplinks[0][k].source.link);
        for (int k=0; k<SLOTS; k++)
            if (matched[k].used && matched[k].fd == (int)in[j].fd) { read_matched(k); break; }
    }
}
int connect_direct(int i, const void *data, size_t n) {
    Link *l = links + i;
    while (l->active >= 0) {
        int f = l->active;
        Path *p = &l->paths[f];
        if (now < p->deadline && now < p->expires) {
            int sent = send_record(i,f,&p->endpoint,&p->wire,p->rtt,data,n);
            if (sent) {
                // Only during an overdue check. The same opaque record
                // arrives at most once at the application (AXIS replay window).
                if (n && *(const uint8_t *)data == AXIS_MSG_DATA && overdue(p,1)) {
                    Standby *s = best_standby(i,f);
                    Path *other = &l->paths[1-f];
                    if (s) send_record(i,f,&s->addr,&s->wire,s->rtt,data,n);
                    else if (host->uplinks && now < other->deadline && now < other->expires)
                        send_record(i,1-f,&other->endpoint,&other->wire,other->rtt,data,n);
                    else if (host->ice && ice_direct(i)) ice_send(i,data,n);
                }
                return 1;
            }
            // A queue full or a packet too large is not a route change.
#ifdef _WIN32
            int err = WSAGetLastError();
            if (err != WSAENETDOWN && err != WSAENETUNREACH && err != WSAEHOSTUNREACH &&
                err != WSAEADDRNOTAVAIL) return -1;
#else
            if (errno != ENETDOWN && errno != ENETUNREACH && errno != EHOSTUNREACH &&
                errno != EADDRNOTAVAIL && errno != ENODEV) return -1;
#endif
            p->deadline = p->probe = 0;
        }
        // Use an already verified alternative, or let the caller use its relay.
        select_path(i);
    }
    return candidate_direct_send(i,data,n);
}
int connect_send(int i, uint8_t *data, size_t n) {
    int sent = connect_direct(i, data, n);
    int f = links[i].active;
    if (sent == 1 && n && data[0]==AXIS_MSG_DATA && f >= 0 && (alternatives[i][f] || host->ice))
        remember_record(i,f,links[i].paths+f,data,n);
    if (sent) return sent;
    // Another member's login cannot invalidate a verified TURN path.
    return host->turn ? ice_send(i,data,n) : 0;
}
uint64_t connect_quality(int i, int *weak) {
    static uint64_t serial;
    *weak = 0;
    if (links[i].active < 0) return 0;
    Path *p = links[i].paths + links[i].active;
    if (now >= p->deadline || now >= p->expires) return 0;
    if (!p->wire.route) p->wire.route = ++serial;
    *weak = now < p->wire.impaired;
    return p->wire.route;
}
double connect_rtt(int i) {
    const Link *l = links + i;
    return l->active < 0 ? -1 : l->paths[l->active].rtt;
}
void connect_relay(int peer, int up) {
    // Only an established relay provided a stream-bound observation.
    // A failed login must not erase a fresh, independent member reply.
    if (relay.up && (!up || peer != relay.peer)) connect_witness(NULL);
    // A previous relay's list of online peers cannot authorize forwarding
    // through the next one. Keep direct path proofs and established pairs.
    if (peer != relay.peer)
        for (int i=0; i<npeers; i++) links[i].known = 0;
    relay = (Relay){peer, up};
}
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
    connect_witness(NULL);
    forget_uplinks(!from);
    candidate_close(); // ICE and TCP descriptors use the former places
    stun_reset();
    static Link saved[SLOTS];
    for (int i=0; i<npeers; i++)
        for (int f=0; f<FAMILIES; f++) size_clear(i, f, &links[i].paths[f].wire);
    memcpy(saved, links, sizeof saved);
    memset(links, 0, sizeof links);
    peers = list, npeers = count, self = me;
    for (int i = 0; i < count; i++) {
        if (from && from[i] >= 0) links[i] = saved[from[i]];
        else links[i].active = -1;
        links[i].known = 0;
    }
    interval = INTERVAL;
    network_changed = 0;
    retry_hints = 0;
#ifdef AXIS_PACKET_FLOW
    next_interfaces = 0;
#endif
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
        if (!protect(fd, f)) { socket_close(fd); continue; }
        if (f) setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&one, sizeof one);
        else setsockopt(fd, SOL_SOCKET, SO_BROADCAST, (const char *)&one, sizeof one);
        if (bind(fd, &a.sa, addrsize(f))) socket_close(fd);
        else {
            data_space(fd);
            udp[f] = fd;
            pktinfo[f] = enable_pktinfo(fd,f);
        }
    }
    ice_init();
}
void connect_close(void) {
    if (!host) return;
    forget_uplinks(1);
    match_close();
    dial_reset();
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
        pktinfo[f] = 0;
    }
    for (int i=0; i<npeers; i++)
        for (int f=0; f<FAMILIES; f++) size_clear(i, f, &links[i].paths[f].wire);
    axis_wipe(links, sizeof links);
    started = packets = bytes = npeers = 0;
    peers = NULL;
    host = NULL;
}
