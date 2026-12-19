#include "transport.h"

// Retain the Python preview's bounded probe cadence and authenticated path lease.
enum { INTERVAL = 350, LEASE = PATH_LEASE_MS, DEADLINE = 3 * INTERVAL };
typedef struct {
    uint8_t nonce[32];
    int64_t sent;
} Challenge;
typedef struct {
    Addr announced, endpoint, pending, last;
    // Keep one challenge per cadence inside the existing path deadline.
    Challenge probes[DEADLINE / INTERVAL];
    uint8_t extra[32];
    int64_t expires, lan_until, deadline, probe, next_hint, pending_until;
    uint64_t received, seq;
    int mapped, outstanding, answers, misses;
    double rtt, loss;
} Path;
typedef struct {
    int fd, known, active, shared;
    unsigned cursor;
#ifdef AXIS_PACKET_FLOW
    int64_t indirect_until;
#endif
    char hint[32];
    uint8_t boot[16];
    Addr fallback;
    Path paths[2];
} Link;
static Link links[SLOTS];
static int64_t refresh, started;
static uint64_t packets, bytes;
#ifdef AXIS_PACKET_FLOW
uint64_t flow_sent;
#endif
static int interval = INTERVAL;
static struct {
    int fd, seconds, ack;
    int64_t until;
    uint8_t token[32];
} idle = {.fd = -1, .seconds = 5};

// A disposable tuple isolates the silent interval from traffic on the live path.
static void sample(Addr *target, uint8_t *token) {
    if (!options.idle || !idle.seconds || idle.fd >= 0 || upstream < 0) return;
    int fd = nonblock(socket(AF_INET, SOCK_DGRAM, 0));
    if (fd < 0) return;
    uint8_t request[33] = {idle.seconds};
    memcpy(request + 1, token, 32);
    if (connect(fd, &target->sa, addrsize(0)) || send(fd, request, 33, 0) != 33) {
        socket_close(fd);
        return;
    }
    idle.fd = fd;
    idle.ack = 0;
    memcpy(idle.token, token, 32);
    idle.until = now + 1000 * (idle.seconds + 1);
}
static void measure(void) {
    if (idle.fd < 0) return;
    uint8_t b[33], mac[32];
    if (recv(idle.fd, b, sizeof b, 0) == 32) {
        filter_tag(mac, upstream, idle.token, idle.ack ? idle.seconds : 2);
        if (!axis_ct_compare(b, mac, 32)) {
            if (!idle.ack) { idle.ack = 1; return; }
            interval = idle.seconds * 500;
            printf("Idle UDP survived %d s, keepalive %d ms\n", idle.seconds, interval);
            idle.seconds = idle.seconds == 5 ? 15 : 0;
            idle.ack = 0;
            idle.until = now;
        }
    }
    if (now < idle.until) return;
    if (idle.ack) {
        printf("Idle UDP %d s return not seen\n", idle.seconds);
        idle.seconds = 0;
    }
    socket_close(idle.fd);
    idle.fd = -1;
}
static void check_send(int f, Addr *a, const void *b, size_t n) {
    if (!started) started = now;
    if (sendto(udp[f], b, n, 0, &a->sa, addrsize(f)) == (ssize_t)n) {
        packets++;
        bytes += n;
    }
}
void node_close(void) {
    stun_reset();
    candidate_close();
    mapping_close();
    if (idle.fd >= 0) socket_close(idle.fd);
    if (options.check_udp && started && now > started) {
        double hour = 3600000.0 / (now - started);
        printf("UDP path checks sent %llu packets %llu payload bytes, %.0f packets %.0f bytes per hour estimated\n",
               (unsigned long long)packets, (unsigned long long)bytes, packets * hour, bytes * hour);
    }
}

const char *bridge_endpoint(int i, const char *ip) {
    // Directory peers must prove a Mesh path. Static engine fallback
    // would forward traffic after a path expired, even across networks.
    if (!relay && ip && !directory_group(network)) {
        Addr *a = &links[i].fallback;
        a->v4.sin_family = AF_INET;
        a->v4.sin_port = htons(42100);
        CHECK(inet_pton(AF_INET, ip, ipbytes(a)) == 1, "invalid direct endpoint");
    }
    return links[i].hint;
}
int tunnel_fd(int i) { return links[i].fd; }
static struct sockaddr_in tunnel;

#include "pair_path.h"
void deliver(int i, const uint8_t *data, size_t n) {
    if (n >= 4 && !memcmp(data, "AXK7", 4)) { pair_receive(i, data, n); return; }
    tunnel.sin_port = tunnel_port;
    sendto(links[i].fd, data, n, 0, (const struct sockaddr *)&tunnel, sizeof tunnel);
}
static void open_link(int i) {
    Link *l = links + i;
    l->active = -1;
    l->fd = -1;
    if (i == local_id) return;
    // Data lanes can use different source ports. A connected UDP
    // socket would discard them before Mesh could forward ciphertext.
    struct sockaddr_in dst = tunnel;
    dst.sin_port = 0;
    int fd = nonblock(socket(AF_INET, SOCK_DGRAM, 0));
    socklen_t len = sizeof dst;
    CHECK(fd >= 0 && !bind(fd, (struct sockaddr *)&dst, len) &&
              !getsockname(fd, (struct sockaddr *)&dst, &len),
          "cannot open tunnel bridge");
    l->fd = fd;
    snprintf(l->hint, sizeof l->hint, "127.0.0.1:%u", ntohs(dst.sin_port));
}
static int64_t retry_hints;
void remap_links(const Policy *old, const Policy *next, int me) {
    if (idle.fd >= 0) socket_close(idle.fd);
    idle.fd = -1;
    idle.seconds = 5;
    interval = INTERVAL;
    candidate_close(); // ICE and TCP descriptors use the old roster indexes.
    stun_reset();
    reset_controls();
    static Link saved[SLOTS];
    memcpy(saved, links, sizeof saved);
    memset(links, 0, sizeof links);
    local_id = me;
    for (int i = 0; i < old->count; i++)
        if (saved[i].fd >= 0 && retained(old, i, next) < 0) socket_close(saved[i].fd);
    for (int j = 0; j < next->count; j++) {
        int i = retained(next, j, old);
        unhex(members[j].key, next->nodes[j].key);
        if (i < 0) open_link(j);
        else {
            links[j] = saved[i];
            links[j].known = 0;
        }
    }
    retry_hints = 0;
}
void node_init(void) {
    tunnel.sin_family = AF_INET;
    tunnel.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int i = 0; i < network->count; i++) {
        open_link(i);
    }
}
// A member relay observes the outer socket, not the overlay TCP address.
// Export only endpoints with a live challenge response.
int observed_peer(int i, int f, Addr *out) {
    if (i < 0 || i >= network->count || i == local_id) return 0;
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
    // Keep IPv6 warm for immediate fallback on managed networks.
    if (options.automatic && score[0] >= 0) best = 0;
    if (best == l->active)
        return;
    if (!options.automatic && best >= 0 && l->active >= 0 && score[l->active] >= 0) {
        double gain = score[l->active] - score[best];
        if (gain < 5 || gain < score[l->active] * 0.2)
            return;
    }
    if (l->active == 0 && l->paths[0].mapped && now >= l->paths[0].deadline) {
        puts("mapped path withdrawn");
        l->paths[0].mapped = 0;
        l->paths[0].expires = 0;
        if (streams->active && streams->peer >= 0) queue(streams, 'W', members[i].key, 32);
    }
    l->active = best;
    const char *ip = network->nodes[i].ip;
    if (best < 0)
        printf("%s %s\n", ip, streams->active && streams->peer >= 0 ? "relay" : "waiting");
    else
        printf("%s IPv%d %.2f ms %sdirect\n", ip, best ? 6 : 4, l->paths[best].rtt, l->paths[best].mapped ? "mapped " : "");
}
// The kernel sends data lanes from additional ports. Never accept a
// handshake there. Authentication and replay checks stay in the core.
static int lane_packet(const uint8_t *b, size_t n) {
    uint32_t index;
    return !axis_peek_index(b, n, &index) && b[15] && b[15] < AXIS_LANES;
}
void outgoing(int i) {
    Link *l = links + i;
    for (int j = 0; j < 64; j++) {
        uint8_t b[32 + 2049];
        struct sockaddr_in from;
        socklen_t size = sizeof from;
        ssize_t n = recvfrom(l->fd, b + 32, 2049, 0, (struct sockaddr *)&from, &size);
        if (n <= 0)
            return;
        if (n > 2048 || from.sin_addr.s_addr != tunnel.sin_addr.s_addr) continue;
        if (from.sin_port != tunnel_port && !lane_packet(b + 32, n)) continue;
        if (l->active >= 0) {
            Path *path = &l->paths[l->active];
            if (now >= path->deadline || now >= path->expires ||
                !send_udp(l->active, &path->endpoint, b + 32, n)) continue;
        } else if (!l->known || !candidate_send(i, b + 32, n)) {
            // Never try to reach the relay through its own inner stream.
            if ((options.share && online(i)) || (inner_seed == i && upstream == i)) continue;
            Stream *dst = online(i);
            if (!dst && (!streams->active || streams->peer < 0 || !l->known)) {
                if (l->fallback.sa.sa_family) send_udp(0, &l->fallback, b + 32, n);
                continue;
            }
            memcpy(b, members[dst ? local_id : i].key, 32);
            Stream *target = dst ? dst : streams;
            size_t before = target->queued;
            queue(target, 'F', b, n + 32);
            if (target->fail || target->queued == before) continue;
        }
#ifdef AXIS_PACKET_FLOW
        if (l->active < 0) l->indirect_until = now + LEASE;
        if (n > AXIS_OVERHEAD && axis_msg_type(b + 32, n) == AXIS_MSG_DATA)
            flow_sent += n - AXIS_OVERHEAD;
#endif
    }
}
// Automatic peers bind to the admin fingerprint and admission-specific
// pair keys so they can exchange updates across revisions. Legacy proofs
// continue to bind to the exact policy bytes.
static size_t prefix(uint8_t *out) {
    memcpy(out, DOMAIN, sizeof(DOMAIN) - 1);
    memcpy(out + sizeof(DOMAIN) - 1, digest, 32);
    return sizeof(DOMAIN) - 1 + 32;
}
static void authenticate(Stream *s, uint8_t *challenge) {
    uint8_t data[48 + AXIS_DSA_SIG], msg[192];
    size_t o = prefix(msg);
    memcpy(data, members[local_id].key, 32);
    memcpy(data + 32, instance, 16);
    memcpy(msg + o, challenge, 32);
    memcpy(msg + o + 32, data, 48);
    memcpy(msg + o + 80, s->binding, 32);
    CHECK(!axis_dsa_sign(data + 48, msg, o + 112, "AXIS member login v4", identity_key->sk),
          "login signature failed");
    axis_sha3(s->challenge, msg, o + 112);
    queue(s, 'A', data, sizeof data);
}
void advertise(int i, int f, const uint8_t *data, int lan) {
    Addr a = {0};
    a.sa.sa_family = family(f);
    int len = f ? 16 : 4;
    memcpy(ipbytes(&a), data, len);
    memcpy(port(&a), data + len, 2);
    if (!*port(&a) || !valid_address(&a) || (network->hub && equal(&a, hubs + f)) || udp[f] < 0)
        return;
    for (int j = 0; j < network->count; j++) {
        if (!f && !strcmp(network->nodes[j].ip, inet_ntoa(a.v4.sin_addr)))
            return;
        Path *other = &links[j].paths[f];
        if (i != j && other->expires > now && equal(&a, &other->endpoint))
            return;
    }
    Path *p = &links[i].paths[f];
    if (!lan && now < p->lan_until) return;
    if (!equal(&a, &p->announced) || now >= p->expires) {
        p->announced = p->endpoint = a;
        p->deadline = p->probe = p->pending_until = p->outstanding = p->misses = 0;
        p->rtt = p->loss = 0;
    }
    p->expires = now + LEASE;
    if (lan) {
        // An authenticated, nonce-bound LAN reply already proves the
        // on-link address. Native engines do not speak WAN probes.
        p->lan_until = now + 2 * LAN_WINDOW_MS;
        if (*port(&a) == htons(42100))
            p->expires = p->probe = p->deadline = p->lan_until;
    }
    select_path(i);
}
void available(int i, const uint8_t *boot) {
    Link *l = links + i;
    if (l->known && !memcmp(l->boot, boot, 16)) return;
    if (options.automatic) {
        memcpy(l->boot, boot, 16);
        l->known = 1;
        return;
    }
    if (l->known) install(network->nodes + i, i, l->hint, NULL);
    memcpy(l->boot, boot, 16);
    l->known = 1;
    memset(l->paths, 0, sizeof l->paths);
    l->active = -1;
    printf("%s available via %s\n", network->nodes[i].ip, online(i) || (streams->active && streams->peer >= 0) ? "relay" : "LAN");
}
static void diagnostic(Stream *s, const uint8_t *data) {
    const char *state[] = {"", "outbound unseen, return unknown",
        "outbound seen, return unconfirmed", "outbound and return confirmed"};
    UdpReport r;
    memcpy(&r, data, sizeof r);
    if (r.status > UDP_CONFIRMED) return;
    UdpReport *prev = &s->check.report;
    if (r.status && (prev->status != r.status || prev->tested != r.tested ||
                     s->check.previous != s->check.arrived)) {
        printf("UDP IPv4: %s", state[r.status]);
        for (int i = 0; i < 2; i++)
            if (r.tested & (1u << i))
                printf(", another %s: %s", i ? "IP" : "port",
                       s->check.arrived & (1u << i) ? "confirmed" : "no reply observed");
        puts("");
    }
    *prev = r;
    s->check.previous = s->check.arrived;
    s->check.arrived = s->check.issued = 0;
    if (r.status != UDP_CONFIRMED) return;
    for (int i = 0; i < network->count; i++) {
        Path *p = links[i].paths;
        int shared = now < p->deadline && now < p->expires && equal(&p->last, &p->endpoint) &&
                     !memcmp(ipbytes(&p->last), r.external, 4);
        if (shared && !links[i].shared)
            printf("%s verified shared external address\n", network->nodes[i].ip);
        links[i].shared = shared;
    }
}
void node_frame(Stream *s, uint8_t *b, size_t n) {
    if (s->peer < 0) {
        if (s->peer == -1 && n == 33 && *b == 'H') {
            authenticate(s, b + 1);
            s->peer = -2;
            return;
        }
        if (s->peer != -2 || n != 1 + AXIS_DSA_SIG || *b != 'Y' ||
            axis_dsa_verify(b + 1, s->challenge, 32, "AXIS hub login v4",
                            network->nodes[upstream].auth.pk)) {
            s->fail = 1;
            return;
        }
        s->peer = local_id;
        refresh = 0;
        puts(upstream == network->count ? "Hub connected" : "Member seed connected");
        return;
    }
    if (*b == 'W' && n == 1) { mapping_refresh(); return; }
    if (*b == 'D' && n == 1 + sizeof(UdpReport) && options.check_udp) {
        diagnostic(s, b + 1);
        return;
    }
    if ((*b == 'K' || *b == '6') && n == 33) {
        int f = *b == '6';
        Addr outer;
        Addr *target = upstream == network->count ? hubs + f : &s->address;
        if (options.automatic) {
            if (!observed_peer(upstream, f, &outer)) return;
            target = &outer;
        }
        if (!f && options.check_udp && target->sa.sa_family == AF_INET) {
            if (s->check.report.status == UDP_CONFIRMED) sample(target, b + 1);
            memcpy(s->check.token, b + 1, 32);
            s->check.issued = 1;
        }
        if (!relay && (options.automatic || upstream != inner_seed) && target->sa.sa_family == family(f))
            send_udp(f, target, b + 1, 32);
        return;
    }
    if (n < 33)
        return;
    int i = lookup(b + 1);
    if (i < 0 || i == local_id)
        return;
    Link *l = links + i;
    if (*b == 'N' && n == 49) {
        // A volunteer can suggest paths but must not tear down someone
        // else's live direct session by announcing a different boot ID.
        if (!options.automatic && upstream != network->count && i != upstream && l->active >= 0) return;
        available(i, b + 33);
        if (!directory_group(network) || paired[i]) candidate_start(i, b + 33);
        if (i == upstream && i != inner_seed && !relay) {
            uint8_t addr[18];
            int len = s->f ? 16 : 4;
            memcpy(addr, ipbytes(&s->address), len);
            memcpy(addr + len, port(&s->address), 2);
            advertise(i, s->f, addr, 0);
        }
    } else if (*b == 'X' && l->known && (options.tcp || options.ice || options.automatic))
        candidate_receive(i, b + 33, n - 33);
    else if (*b == 'F' && l->known && n > 33 && n <= 2081) {
        static int reported;
        if (upstream == inner_seed && !reported) { puts("member relay received ciphertext"); reported = 1; }
        deliver(i, b + 33, n - 33);
    }
    else if (!relay && l->known && (((*b == 'E' || *b == 'M') && n == 39) || (*b == 'V' && n == 51))) {
        if (options.automatic) {
            int f = *b == 'V';
            if (now < l->paths[f].deadline || (!f && !usable_v4(b + 33))) return;
        }
        advertise(i, *b == 'V', b + 33, 0);
        if (*b != 'V') l->paths[0].mapped = *b == 'M';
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
    p->answers = 0;
    p->misses++;
    p->probe = now + (p->misses >= 10 ? 5000 : INTERVAL);
    randombytes(p->probes[0].nonce, 32);
    if (options.automatic && now >= p->deadline && p->misses % 2) {
        // The receiving side may have no usable hint for this NATed peer.
        // Authenticate before requesting a return-path check. No stable ID.
        memcpy(b, "AXQ6", 4);
        memcpy(b + 4, p->probes[0].nonce, 32);
        randombytes(b + 36, 32);
        memcpy(msg, b, 68);
        memcpy(msg + 68, members[i].key, 32);
        tag(b + 68, i, msg, 100);
        check_send(f, &p->endpoint, b, 100);
    } else if (!links[i].known || p->misses % 2) {
        memcpy(b, "AXP3", 4);
        memcpy(b + 4, p->probes[0].nonce, 32);
        check_send(f, &p->endpoint, b, 36);
    } else {
        memcpy(b, "AXH3", 4);
        memcpy(b + 4, instance, 16);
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
#ifndef _WIN32
#include <ifaddrs.h>
#endif
#include "direct_path.h"
void node_tick(void) {
    if (options.automatic && now >= retry_hints) {
        for (int i = 0; i < network->count; i++) {
            if (i == local_id) continue;
            if (retry_hints && links[i].active < 0 && !(links[i].known && streams->active && streams->peer >= 0))
                printf("%s unreachable: no verified direct path or connected relay\n", network->nodes[i].ip);
            try_hints(i);
        }
        retry_hints = now + LEASE;
    }
    if (streams->active && upstream == inner_seed && links[upstream].active < 0) streams->fail = 1;
    measure();
    mapping_tick();
    if (!relay) {
        signal_paths();
        stun_tick();
    }
    if (streams->active && streams->peer >= 0 && now >= refresh) {
        queue(streams, 'K', NULL, 0);
        refresh = now + 1000;
    }
    if (relay)
        return;
    for (int i = 0; i < network->count; i++)
        if (links[i].known || (options.automatic && i != local_id)) {
            select_path(i);
            if (directory_group(network)) pair_tick(i);
            Path *v4 = &links[i].paths[0];
            if (options.automatic && !v4->mapped && now >= v4->deadline &&
                now < v4->expires) {
                // A departed LAN cannot recover by probing its private address.
                // Reuse signed hints without waiting for the entire lease.
                int departed = now >= v4->probe && !usable_v4(ipbytes(&v4->endpoint));
                if (departed || (network->nodes[i].alternate[0][0] && v4->misses >= 10)) {
                    if (departed) v4->lan_until = 0;
                    v4->expires = 0;
                    try_hints(i);
                }
            }
            candidate_tick(i, links[i].active >= 0);
            for (int f = 0; f < 2; f++) {
                Path *p = &links[i].paths[f];
                if (now < p->expires && now >= p->probe)
                    probe(i, f, p);
            }
        }
}
static void answer(int i, int f, Path *p, const uint8_t *nonce) {
    // A joining device can finish adapter setup after we have backed off.
    // Restore the normal probe cadence on its signed tuple, never trust
    // the inbound probe as evidence and never exceed the normal rate.
    if (options.automatic && p->probe > now + INTERVAL && !p->answers)
        p->probe = now + INTERVAL;
    if (p->answers >= 3)
        return;
    p->answers++;
    uint8_t msg[128], out[68];
    size_t o = prefix(msg);
    memcpy(msg + o, members[i].key, 32);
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
    memcpy(msg + o, instance, 16);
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
    memcpy(msg + o, members[local_id].key, 32);
    memcpy(msg + o + 32, b + 4, 32);
    if (!valid_tag(b + 36, i, msg, o + 64))
        return;
    if (alt) {
        p->endpoint = *addr;
        printf("%s verified peer-reflexive port\n", network->nodes[i].ip);
    } else {
        double sample = now - p->probes[match].sent;
        p->rtt = p->rtt ? 0.75 * p->rtt + 0.25 * sample : sample;
        for (int j = match + 1; j < p->outstanding; j++)
            p->loss = 0.8 * p->loss + 0.2;
        p->loss *= 0.8;
    }
    if (p->last.sa.sa_family && !equal(&p->last, addr))
        printf("%s verified endpoint change\n", network->nodes[i].ip);
    p->last = *addr;
    // Retire the authenticated challenge and all older ones. A changed
    // endpoint must never inherit pending challenges from its predecessor.
    p->outstanding = alt ? 0 : match;
    p->misses = 0;
    p->pending_until = 0;
    int cadence = f || (options.automatic && i != upstream) ? INTERVAL : interval;
    p->deadline = now + cadence + 2 * INTERVAL;
    p->expires = now + LEASE;
    p->probe = p->probes[0].sent + cadence;
    select_path(i);
}
void node_udp(int f, Addr *a, uint8_t *b, size_t n) {
    if (!f && n == 32 && options.check_udp && streams->active && streams->check.issued) {
        Addr base = upstream == network->count ? hubs[0] : streams->address;
        if (options.automatic && !observed_peer(upstream, 0, &base)) return;
        for (int i = 0; i < 2; i++) {
            Addr src = base;
            if (i) memcpy(ipbytes(&src), streams->check.report.other_ip, 4);
            else memcpy(port(&src), streams->check.report.other_port, 2);
            if (equal(&src, &base) || !equal(a, &src)) continue;
            uint8_t mac[32];
            filter_tag(mac, upstream, streams->check.token, i);
            if (!axis_ct_compare(mac, b, 32)) streams->check.arrived |= 1u << i;
            return;
        }
    }
    if (!f && stun_receive(a, b, n))
        return;
    Addr outer;
    if (n == 32 && streams->active && streams->peer >= 0 &&
        (options.automatic ? observed_peer(upstream, f, &outer) && equal(a, &outer) :
         equal(a, upstream == network->count ? hubs + f : &streams->address))) {
        if (streams->peer >= 0)
            queue(streams, 'U', b, 32);
        return;
    }
    if (!*port(a) || n < 4)
        return;
    // A static peer speaks E047 directly. The core authenticates every
    // packet. A matching address alone never establishes a dynamic path.
    if (!f && b[0] >= 1 && b[0] <= 6)
        for (int i = 0; i < network->count; i++)
            if (same_ip(a, &links[i].fallback) &&
                (*port(a) == *port(&links[i].fallback) || lane_packet(b, n))) {
                deliver(i, b, n);
                return;
            }
    if (options.automatic && n == 100 && !memcmp(b, "AXQ6", 4) && valid_address(a)) {
        // Bound pre-authentication work across the whole group to the
        // normal probe budget, including requests with no matching tag.
        static int64_t window;
        static int remaining;
        if (now >= window) { window = now + INTERVAL; remaining = FAMILIES * network->count; }
        if (!remaining) return;
        remaining--;
        uint8_t msg[100];
        memcpy(msg, b, 68);
        memcpy(msg + 68, members[local_id].key, 32);
        for (int i = 0; i < network->count; i++) {
            Path *p = &links[i].paths[f];
            if (i == local_id || now < p->next_hint || !valid_tag(b + 68, i, msg, sizeof msg)) continue;
            p->next_hint = now + INTERVAL;
            if (now >= p->deadline && now >= p->pending_until) {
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
    for (int i = 0; i < network->count; i++) {
        Path *p = &links[i].paths[f];
        if (now < p->expires && equal(a, &p->endpoint)) {
            exact = i;
            break;
        }
    }
    for (int i = 0; i < network->count; i++) {
        Path *p = &links[i].paths[f];
        if (options.automatic && now < p->pending_until && equal(a, &p->pending) &&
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
        else if (exact != i && now < p->lan_until && *port(&p->endpoint) == htons(42100) && lane_packet(b, n))
            deliver(i, b, n);
        else if (exact == i) {
            if (n == 36 && !memcmp(b, "AXP3", 4))
                answer(i, f, p, b + 4);
            else if (n >= 4 && !memcmp(b, "AXK7", 4) && now < p->deadline) pair_receive(i, b, n);
            else if (b[0] >= 1 && b[0] <= 6)
                deliver(i, b, n);
        }
    }
}

#ifdef AXIS_PACKET_FLOW
int flow_latency(int i) {
    const Link *l = links + i;
    if (l->active < 0) return now < l->indirect_until ? -1 : 0;
    double ms = l->paths[l->active].rtt;
    return ms > 0 ? (ms < 1 ? 1 : (int)(ms + 0.5)) : -1;
}

void flow_node_close(void) {
    if (network) node_close();
    for (int i = 0; i < SLOTS; i++) {
        if (*links[i].hint && links[i].fd >= 0) socket_close(links[i].fd);
        forget_exchange(i);
    }
    axis_wipe(links, sizeof links);
    axis_wipe(paired, sizeof paired);
    axis_wipe(previous, sizeof previous);
    idle.fd = -1;
    idle.seconds = 5;
    interval = INTERVAL;
    refresh = started = retry_hints = packets = bytes = flow_sent = 0;
}
#endif
