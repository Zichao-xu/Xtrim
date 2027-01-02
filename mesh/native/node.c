// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#include "transport.h"
#include "path_cache.h"
#include "service_cache.h"

// The engine's local bridge to each member. Connect holds the path.
typedef struct {
    int fd, shared;
    int fallback;
    int64_t indirect_until, heard;
    struct { int64_t until; size_t bytes; } notices[WINDOW];
    unsigned notice;
    uint8_t *waiting;
    size_t length;
    int64_t discard;
    char hint[32];
} Link;
static Link links[SLOTS];
static int64_t refresh;
#ifdef AXIS_PACKET_FLOW
uint64_t flow_sent;
#endif
static struct {
    int fd, seconds, ack;
    int64_t until;
    uint8_t token[32];
} idle = {.fd = -1, .seconds = 5};

// A disposable tuple isolates the silent interval from traffic on the live path.
static void sample(Addr *target, uint8_t *token) {
    if (!idle.seconds || idle.fd >= 0 || upstream < 0) return;
    int fd = nonblock(socket(AF_INET, SOCK_DGRAM, 0));
    if (fd < 0) return;
    if (!protect_outer(fd, 0)) { socket_close(fd); return; }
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
            connect_cadence(idle.seconds * 500);
            printf("Idle UDP survived %d s, keepalive %d ms\n", idle.seconds, idle.seconds * 500);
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
static void discard_waiting(void) {
    for (int i = 0; i < SLOTS; i++) {
        free(links[i].waiting);
        links[i].waiting = NULL;
    }
}
static void repair_clear(void);
void node_close(void) {
    repair_clear();
    discard_waiting();
    cache_flush(1);
    memset(&path_cache, 0, sizeof path_cache);
    connect_close();
    if (idle.fd >= 0) socket_close(idle.fd);
}
static int relayed(void) { return streams->active && streams->peer >= 0; }

// The local AXIS endpoint is a loopback bridge. Only Mesh knows how its
// traffic left this device. A queued frame alone never proves a peer live.
void member_heard(int i) { links[i].heard = now; }
// The engine returns encrypted packets asynchronously, sometimes on
// different lanes. Match only a recent local notice for this peer, once,
// by its exact inner length. Never suppress the packet itself.
void member_notice(int i, size_t bytes) {
    Link *l = links + i;
    unsigned slot = l->notice++ % WINDOW;
    l->notices[slot].bytes = bytes;
    l->notices[slot].until = now + RETRY_MS;
}
static int application(Link *l, size_t bytes) {
    if (bytes < 20) return 0; // Minimum IPv4 header; excludes empty DATA and AXIS control frames.
    for (int j = 0; j < WINDOW; j++) {
        if (bytes == l->notices[j].bytes && now < l->notices[j].until) {
            l->notices[j].until = 0;
            return 0;
        }
    }
    return 1;
}
int64_t member_seen(int i) { return links[i].heard; }
int member_path(int i) {
    if (!connect_local_network()) return PATH_UNKNOWN;
    Link *l = links + i;
    if (!l->heard || !has_pair(i)) return PATH_UNKNOWN;
    // Two intervals are one lost or late notice, while the path checks may all succeed.
    if (now - l->heard >= 3 * NOTICE_MS) return PATH_RECOVERING;
    if (connect_reachable(i)) return PATH_DIRECT;
    return now < l->indirect_until ? l->fallback : PATH_RECOVERING;
}

static struct sockaddr_in tunnel;

static void deliver_record(int i, const uint8_t *data, size_t n) {
    if (!n || *data < 1 || *data > 6) return;
    tunnel.sin_port = tunnel_port;
    sendto(links[i].fd, data, n, 0, (const struct sockaddr *)&tunnel, sizeof tunnel);
}
#include "repair.h"
int tunnel_fd(int i) {
    Repair *r = repair+i;
    return r->codec && now < r->ready && kl_full(r->codec) ? -1 : links[i].fd;
}
#include "pair_path.h"
void deliver(int i, const uint8_t *data, size_t n) {
    if (n >= 4 && !memcmp(data, "AXK7", 4)) { pair_receive(i, data, n); return; }
    if (!repair_input(i,data,n)) deliver_record(i,data,n);
}
static void open_link(int i) {
    Link *l = links + i;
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
    receive_capacity(fd, KL_FLIGHT_BYTES);
    l->fd = fd;
    snprintf(l->hint, sizeof l->hint, "127.0.0.1:%u", ntohs(dst.sin_port));
}
// What Connect may know of a member. pair_roster adds the secret.
static void introduce(int i, const Policy *p) {
    Peer *m = members + i;
    const Card *c = p->nodes + i;
    unhex(m->key, c->key);
    memcpy(m->inner, c->ip, sizeof m->inner);
    m->port = HUB_PORT;
    memcpy(m->v6, c->hints.v6, 16);
    _Static_assert(sizeof c->alternate + 8 == sizeof m->v4, "address hints");
    memcpy(m->v4, c->hints.v4, 4);
    memcpy(m->v4 + 1, c->alternate, sizeof c->alternate);
    // The signed endpoint joins the same authenticated probe rotation.
    if (inet_pton(AF_INET, p->info[i].endpoint, m->v4[ALTERNATES - 1]) != 1) memset(m->v4[ALTERNATES - 1], 0, 4);
}
void remap_links(const Policy *old, const Policy *next, int me) {
    repair_clear();
    discard_waiting();
    if (idle.fd >= 0) socket_close(idle.fd);
    idle.fd = -1;
    idle.seconds = 5;
    reset_controls(next);
    static Link saved[SLOTS];
    int from[SLOTS];
    memcpy(saved, links, sizeof saved);
    memset(links, 0, sizeof links);
    local_id = me;
    for (int i = 0; i < old->count; i++)
        if (saved[i].fd >= 0 && retained(old, i, next) < 0) socket_close(saved[i].fd);
    for (int j = 0; j < next->count; j++) {
        int i = from[j] = retained(next, j, old);
        introduce(j, next);
        if (i < 0) open_link(j);
        else links[j] = saved[i];
    }
    connect_peers(members, next->count, me, from[me] < 0 ? NULL : from);
    cache_members(next->count, 0);
}
void node_init(void) {
    tunnel.sin_family = AF_INET;
    tunnel.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int i = 0; i < network->count; i++) {
        open_link(i);
    }
}
// The kernel sends data lanes from additional ports. Never accept a
// handshake there. Authentication and replay checks stay in the core.
static int lane_packet(const uint8_t *b, size_t n) {
    uint32_t index;
    return !axis_peek_index(b, n, &index) && b[15] && b[15] < AXIS_LANES;
}
#ifdef AXIS_PACKET_FLOW
// A writable socket can still buffer records after member notices have
// stopped. Use the same current path for the activity flag and TX display.
static int flow_connected(int i) {
    int path = member_path(i);
    return path == PATH_DIRECT || path == PATH_RELAY;
}
#endif
static void accounted(int i, size_t bytes, int demand) {
#ifdef AXIS_PACKET_FLOW
    if (bytes && flow_connected(i)) flow_sent += bytes;
#else
    if (options.selected && demand) exit_traffic(i);
#endif
}
void outgoing(int i) {
    Link *l = links + i;
    for (int j = 0; j < 64 && tunnel_fd(i)>=0; j++) {
        uint8_t b[32 + 2049];
        struct sockaddr_in from;
        socklen_t size = sizeof from;
        ssize_t n = recvfrom(l->fd, b + 32, 2049, 0, (struct sockaddr *)&from, &size);
        if (n <= 0)
            return;
        if (n > 2048 || from.sin_addr.s_addr != tunnel.sin_addr.s_addr) continue;
        if (from.sin_port != tunnel_port && !lane_packet(b + 32, n)) continue;
        size_t bytes = n > AXIS_OVERHEAD && axis_msg_type(b + 32, n) == AXIS_MSG_DATA
            ? n - AXIS_OVERHEAD : 0;
        int demand = application(l, bytes);
        int sent = repair_put(i,b+32,n,demand) ? 1 : connect_send(i, b + 32, n);
        if (demand && (!sent || connect_alternate_ready(i))) connect_demand(i);
        if (sent < 0) continue;
        if (!sent) {
            // Never try to reach the relay through its own inner stream.
            if ((options.share && online(i)) || (inner_seed == i && upstream == i)) continue;
            Stream *dst = online(i);
            if (!dst && (!relayed() || !connect_known(i))) {
                // No copy went on the wire. Hold only the first application
                // record for this previously authenticated member, for one
                // proof window. Never replay a datagram that was already sent.
                if (demand && l->heard && !l->waiting && (l->waiting = malloc(n))) {
                    memcpy(l->waiting, b + 32, n);
                    l->length = n;
                    l->discard = now + PATH_CHECK_MS;
                }
                continue;
            }
            memcpy(b, members[dst ? local_id : i].key, 32);
            Stream *target = dst ? dst : streams;
            size_t before = target->queued;
            queue(target, 'F', b, n + 32);
            if (target->fail || target->queued == before) continue;
        }
        if (!connect_reachable(i)) {
            l->fallback = !sent || sent == CONNECT_RELAY ? PATH_RELAY : PATH_DIRECT;
            l->indirect_until = now + PATH_LEASE_MS;
        } else l->indirect_until = 0;
        accounted(i, bytes, demand);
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
    connect_witness(r.status == UDP_CONFIRMED ? r.external : NULL);
    if (r.status != UDP_CONFIRMED) return;
    for (int i = 0; i < network->count; i++) {
        Addr outer;
        int shared = observed_peer(i, 0, &outer) && !memcmp(ipbytes(&outer), r.external, 4);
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
        connect_relay(upstream, 1);
        refresh = 0;
        puts("Member seed connected");
        return;
    }
    if (*b == 'W' && n == 1) { mapping_refresh(); return; }
    if (*b == 'D' && n == 1 + sizeof(UdpReport)) {
        diagnostic(s, b + 1);
        return;
    }
    if ((*b == 'K' || *b == '6') && n == 33) {
        int f = *b == '6';
        Addr outer, *target = &outer;
        if (!observed_peer(upstream, f, &outer)) return;
        if (!f && target->sa.sa_family == AF_INET) {
            if (s->check.report.status == UDP_CONFIRMED) sample(target, b + 1);
            memcpy(s->check.token, b + 1, 32);
            s->check.issued = 1;
        }
        if (target->sa.sa_family == family(f))
            send_udp(f, target, b + 1, 32);
        return;
    }
    if (n < 33)
        return;
    int i = lookup(b + 1);
    if (i < 0 || i == local_id)
        return;
    if (*b == 'N' && n == 49) {
        // A volunteer can suggest paths but must not tear down someone
        // else's live direct session by announcing a different boot ID.
        connect_available(i, b + 33);
        if (paired[i]) connect_exchange(i, psk[i]);
    } else if (!connect_known(i)) return;
    else if (*b == 'X')
        connect_signal(i, b + 33, n - 33);
    else if (*b == 'F' && n > 33 && n <= 2081) {
        static int reported;
        if (upstream == inner_seed && !reported) { puts("member relay received ciphertext"); reported = 1; }
        deliver(i, b + 33, n - 33);
    }
    else if (((*b == 'E' || *b == 'M') && n == 39) || (*b == 'V' && n == 51))
        connect_suggest(i, *b == 'V', b + 33, *b == 'M');
}
void node_tick(void) {
    connect_tick();
    if (streams->active && upstream == inner_seed && !connect_reachable(upstream)) streams->fail = 1;
    measure();
    if (relayed() && now >= refresh) {
        queue(streams, 'K', NULL, 0);
        refresh = now + 1000;
    }
    for (int i = 0; i < network->count; i++) {
        if (i == local_id) continue;
        pair_tick(i);
        repair_tick(i);
        Link *l = links + i;
        if (!l->waiting || (now < l->discard && !connect_reachable(i))) continue;
        if (now < l->discard && has_pair(i) && connect_direct(i, l->waiting, l->length) == 1)
            accounted(i, l->length - AXIS_OVERHEAD, 1);
        free(l->waiting);
        l->waiting = NULL;
    }
    cache_flush(0);
    static int64_t services_at;
    if (now >= services_at) services_flush(), services_at = now + NOTICE_MS;
}
// Relay observations share the outer sockets with Connect.
static int observation(int f, Addr *a, uint8_t *b, size_t n) {
    if (options.share && !f) hub_udp(f, a, b, n);
    if (n != 32 || !streams->active) return 0;
    Addr outer;
    int seen = observed_peer(upstream, f, &outer);
    if (!f && streams->check.issued) {
        if (!seen) return 1;
        for (int i = 0; i < 2; i++) {
            Addr src = outer;
            if (i) memcpy(ipbytes(&src), streams->check.report.other_ip, 4);
            else memcpy(port(&src), streams->check.report.other_port, 2);
            if (equal(&src, &outer) || !equal(a, &src)) continue;
            uint8_t mac[32];
            filter_tag(mac, upstream, streams->check.token, i);
            if (!axis_ct_compare(mac, b, 32)) streams->check.arrived |= 1u << i;
            return 1;
        }
    }
    if (!relayed() || !seen || !equal(a, &outer)) return 0;
    queue(streams, 'U', b, 32);
    return 1;
}
static void signal_peer(int i, const void *data, size_t n) {
    uint8_t msg[32 + 1052];
    CHECK(n <= sizeof msg - 32, "oversize signal");
    memcpy(msg, members[i].key, 32);
    memcpy(msg + 32, data, n);
    queue(streams, 'X', msg, 32 + n);
}
static void mapped(const uint8_t *endpoint) {
    if (relayed()) queue(streams, 'M', endpoint, 6);
    else paired_mapping(endpoint);
}
static void withdrawn(int i) { queue(streams, 'W', members[i].key, 32); }
static void verified(int i, int f, const Addr *endpoint) {
    cache_verified(i, f, endpoint);
    member_moved(i, f);
}
static int paired_tag(int i, const void *message, size_t n, uint8_t out[32]) {
    if (!has_pair(i)) return 0;
    static const char context[] = "Xtrim private stream return";
    axis_hmac(out,psk[i],32,context,sizeof context-1,message,n);
    return 1;
}
void node_open(int self) {
    kl_setup();
    static ConnectHost host;
    static char turn[512];
    host = (ConnectHost){
        .port = HUB_PORT, .mapping = options.mapping, .gateway = options.gateway, .lease = options.lease,
        .ice = options.ice, .no_tcp_offer = options.share, .receive = deliver, .other = observation,
        .signal = signal_peer, .mapped = mapped, .withdrawn = withdrawn,
        .protect = options.selected ? protect_outer : NULL, .verified = verified,
        .uplinks = 1, .receive_bytes = KL_FLIGHT_BYTES,
        .paired_offer = paired_offer,
        .paired_tag = paired_tag,
#ifndef AXIS_PACKET_FLOW
        .primary_link = options.selected ? &uplink : NULL,
        .pin_link = options.selected ? pin_socket : NULL,
        .private_tcp = options.share ? PRIVATE_TCP_DIAL : PRIVATE_TCP_LISTEN,
#else
        .private_tcp = PRIVATE_TCP_DIAL,
#endif
    };
#if defined(__APPLE__) && !defined(AXIS_PACKET_FLOW)
    // A managed controller can restrict transport to its chosen NIC.
    if (mesh_control_fd >= 0) {
        host.uplinks = 0;
        host.private_tcp = PRIVATE_TCP_OFF;
    }
#endif
    if (options.turn) {
        int fd = input(options.turn, 1);
        ssize_t n = fd < 0 ? -1 : read(fd, turn, sizeof turn - 1);
        close(fd);
        turn[n > 0 ? n : 0] = 0;
        host.turn = turn;
    }
    _Static_assert(sizeof DOMAIN - 1 + 32 == sizeof host.context, "path proof context");
    prefix(host.context);
    memcpy(host.instance, instance, 16);
    for (int i = 0; i < network->count; i++) introduce(i, network);
    connect_open(&host, members, network->count, self);
    cache_open(network->count);
#if defined(__APPLE__) && !defined(AXIS_PACKET_FLOW)
    if (mesh_control_fd >= 0 && options.selected)
        CHECK(udp[0] >= 0, "cannot bind the Mesh uplink");
#endif
}

#ifdef AXIS_PACKET_FLOW
int flow_latency(int i) {
    // A traffic sample can outlive both the last member notice and the
    // interface it arrived on. Use the same liveness decision as peers.
    if (!flow_connected(i)) return 0;
    double ms = connect_rtt(i);
    // A verified stream or relay may have no UDP round-trip sample.
    return ms > 0 ? (ms < 1 ? 1 : (int)(ms + 0.5)) : -1;
}

void flow_node_close(void) {
    node_close();
    for (int i = 0; i < SLOTS; i++) {
        if (*links[i].hint && links[i].fd >= 0) socket_close(links[i].fd);
        forget_exchange(i);
    }
    axis_wipe(links, sizeof links);
    axis_wipe(paired, sizeof paired);
    axis_wipe(previous, sizeof previous);
    axis_wipe(asked, sizeof asked);
    idle.fd = -1;
    idle.seconds = 5;
    refresh = flow_sent = 0;
}
#endif
