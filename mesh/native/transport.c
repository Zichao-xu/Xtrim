#include "transport.h"


#include <signal.h>


Member members[SLOTS];
const Policy *network;
const SigningKey *identity_key;
const uint8_t *digest;
uint8_t instance[16];
int local_id, relay, udp[2] = {-1, -1};
int64_t now;
Stream *streams;
static int listener[2] = {-1, -1};
int slots, upstream;
static struct { Addr addr; int id; } seeds[SLOTS + FAMILIES];
static int nseeds;
int inner_seed = -1;
static Addr overlay(int i) {
    Addr a = {0};
    a.v4.sin_family = AF_INET;
    a.v4.sin_port = htons(HUB_PORT);
    CHECK(inet_pton(AF_INET, network->nodes[i].ip, ipbytes(&a)) == 1, "invalid member address");
    return a;
}
static int64_t retry_at;

int lookup(const uint8_t *key) {
    for (int i = 0; i < network->count; i++)
        if (!memcmp(key, members[i].key, 32))
            return i;
    return -1;
}
int same_ip(Addr *a, Addr *b) {
    return a->sa.sa_family == b->sa.sa_family &&
           !memcmp(ipbytes(a), ipbytes(b), a->sa.sa_family == AF_INET6 ? 16 : 4);
}
int equal(Addr *a, Addr *b) { return same_ip(a, b) && *port(a) == *port(b); }
// Each TCP stream carries length-prefixed AXIS packets. The core owns
// handshake, key confirmation, replay windows, control frames and rekeying.
static const axis_endpoint path = {.len = 1, .b = {1}};
static uint64_t ns(void) { return (uint64_t)now * 1000000; }
static void packet(Stream *s, const uint8_t *data, size_t n) {
    if (!n || s->fail)
        return;
    if (n > FRAME + AXIS_OVERHEAD || s->queued + n + 2 > QUEUE) {
        s->fail = 1;
        return;
    }
    if (s->offset + s->queued + n + 2 > QUEUE) {
        memmove(s->output, s->output + s->offset, s->queued);
        s->offset = 0;
    }
    uint8_t *q = s->output + s->offset + s->queued;
    q[0] = n >> 8;
    q[1] = n;
    memcpy(q + 2, data, n);
    s->queued += n + 2;
}
static void emit(void *ctx, const axis_out *out) { packet(ctx, out->msg, out->len); }
static axis_keypair *tx(Stream *s) {
    axis_out out;
    axis_keypair *kp = axis_device_tx(&s->dev, s->remote, ns(), &out);
    emit(s, &out);
    return kp;
}
void queue(Stream *s, uint8_t kind, const void *data, size_t n) {
    if (!s->active || s->fail || !s->remote)
        return;
    if (n > FRAME - 9 || s->queued + n + 11 + AXIS_OVERHEAD > QUEUE) {
        if (kind != 'F')
            s->fail = 1;
        return;
    }
    axis_keypair *kp = tx(s);
    if (!kp) {
        s->fail = 1;
        return;
    }
    // AXIS accepts out-of-order datagrams. Require contiguous Mesh records
    // as well, across rekeys, so a stream cannot silently skip a command.
    uint8_t wire[FRAME + AXIS_OVERHEAD], *q = wire + AXIS_HDR_LEN;
    q[0] = kind;
    for (int i = 0; i < 8; i++)
        q[8 - i] = s->sent >> (8 * i);
    s->sent++;
    if (n)
        memcpy(q + 9, data, n);
    axis_buf b = {wire, n + 9, sizeof wire};
    if (axis_seal_batch(kp, &b, 1) != 1)
        s->fail = 1;
    else
        packet(s, wire, b.len);
    axis_keypair_put(kp);
}
static void drop(Stream *s) {
    int outbound = !s->inbound;
    axis_device_free(&s->dev);
    socket_close(s->fd);
    axis_wipe(s, sizeof *s);
    if (outbound) {
        retry_at = now + (options.member && upstream != inner_seed ? 0 : 2000);
        puts("Seed unavailable, retrying");
    }
}
// A member can carry both tunnel traffic and control streams for the
// same peer. Separate those keys so a handshake cannot cross contexts.
// Dedicated v4 hubs never carry a tunnel and keep their original keys.
static axis_dpeer *control_peer(Stream *s, int i, const axis_endpoint *ep) {
    const uint8_t *pub = i == network->count ? hub_public : members[i].key;
    if (local_id < 0 || i == network->count)
        return axis_device_add_peer(&s->dev, pub, psk[i], ep);
    if (directory_group(network) && !has_pair(i)) return NULL;
    static const uint8_t label[] = "AXIS member control";
    uint8_t key[32];
    axis_kdf(key, NULL, NULL, psk[i], label, sizeof label - 1);
    axis_dpeer *peer = axis_device_add_peer(&s->dev, pub, key, ep);
    axis_wipe(key, sizeof key);
    return peer;
}
static void attach(Stream *s, int fd, int f, Addr *addr) {
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
    s->inbound = s != streams;
    s->fd = fd;
    s->f = f;
    s->address = *addr;
    s->peer = -1;
    s->deadline = now + 5000;
    s->active = 1;
    if (axis_device_init(&s->dev, identity_key->seed, s->inbound ? network->count : 1)) {
        s->fail = 1;
        return;
    }
    // E047 authenticates HELLO against the signed roster before responding.
    // Peer storage is already bounded and allocated by axis_device_init.
    if (s->inbound) {
        for (int i = 0; i < network->count; i++)
            if (i != local_id && (!directory_group(network) || has_pair(i)) && !control_peer(s, i, NULL)) {
                s->fail = 1;
                return;
            }
    } else {
        s->remote = control_peer(s, upstream, &path);
        if (!s->remote) {
            s->fail = 1;
            return;
        }
        axis_keypair *kp = tx(s);
        if (kp)
            axis_keypair_put(kp);
    }
}
static int receive_packet(Stream *s, uint8_t *wire, size_t n) {
    int type = axis_msg_type(wire, n);
    axis_out out;
    if (type != AXIS_MSG_DATA) {
        int rc;
        axis_dpeer *peer = axis_device_control(&s->dev, ns(), 0, wire, n, &path, &out, &rc);
        if (rc != AXIS_HS_OK && rc != AXIS_HS_EREPLAY)
            return 0;
        if (peer && s->remote && peer != s->remote)
            return 0;
        // Bind both login signatures to the authenticated AXIS CONF.
        if (!s->inbound && out.len == AXIS_HS3_LEN && out.msg[0] == AXIS_MSG_CONF && s->peer == -1)
            axis_sha3(s->binding, out.msg, out.len);
        emit(s, &out);
        if (s->inbound && peer && !s->remote && type == AXIS_MSG_CONF) {
            axis_sha3(s->binding, wire, n);
            s->remote = peer;
            randombytes(s->challenge, 32);
            queue(s, 'H', s->challenge, 32);
        }
        return 1;
    }
    uint32_t index;
    if (!s->remote || axis_peek_index(wire, n, &index))
        return 0;
    axis_dpeer *peer;
    axis_keypair *kp = axis_device_rx(&s->dev, index, ns(), &peer);
    if (!kp)
        return 0;
    axis_buf b = {wire, n, n};
    uint8_t status;
    int ok = peer == s->remote && axis_open_batch(kp, &b, 1, &status) == 1 && status == AXIS_OK;
    uint8_t *q = wire + AXIS_HDR_LEN;
    int frame = ok && axis_is_frame(q, b.len);
    if (ok) {
        axis_device_rx_ok(&s->dev, peer, kp, &path, ns(), b.len != 0);
        if (frame) {
            axis_device_frame(&s->dev, peer, kp, q, b.len, &path, ns(), &out);
            emit(s, &out);
        }
    }
    axis_keypair_put(kp);
    if (!ok || frame || !b.len)
        return ok;
    if (b.len < 9 || !q[0])
        return 0;
    uint64_t seq = 0;
    for (int i = 1; i <= 8; i++)
        seq = (seq << 8) | q[i];
    if (seq != s->received++)
        return 0;
    q[8] = q[0];
    if (s->inbound)
        hub_frame(s, q + 8, b.len - 8);
    else
        node_frame(s, q + 8, b.len - 8);
    if (s->peer >= 0)
        s->deadline = now + (s->inbound ? 15000 : 8000);
    return 1;
}
static void process(Stream *s, short events) {
    if (events & (POLLERR | POLLNVAL | POLLHUP)) {
        s->fail = 1;
        return;
    }
    if ((events & POLLOUT) && s->queued) {
        ssize_t n = send(s->fd, s->output + s->offset, s->queued, 0);
        if (n > 0) {
            s->offset += n;
            s->queued -= n;
            if (!s->queued)
                s->offset = 0;
        } else if (!socket_again()) {
            s->fail = 1;
            return;
        }
    }
    if (!(events & POLLIN))
        return;
    for (int budget = 0; budget < 32 && !s->fail; budget++) {
        ssize_t r = recv(s->fd, s->input + s->used, sizeof s->input - s->used, 0);
        if (r <= 0) {
            if (!r || (!socket_again()))
                s->fail = 1;
            return;
        }
        s->used += r;
        size_t off = 0;
        while (s->used - off >= 2) {
            uint8_t *p = s->input + off;
            size_t len = p[0] * 256 + p[1];
            if (!len || len > FRAME + AXIS_OVERHEAD) {
                s->fail = 1;
                return;
            }
            if (s->used - off < len + 2)
                break;
            if (!receive_packet(s, p + 2, len)) {
                s->fail = 1;
                return;
            }
            if (s->fail)
                return;
            off += 2 + len;
        }
        s->used -= off;
        memmove(s->input, s->input + off, s->used);
    }
}
int nonblock(int fd) {
#ifdef _WIN32
    u_long one = 1;
    if (fd >= 0 && ioctlsocket(fd, FIONBIO, &one)) {
#else
    if (fd >= 0 && (fcntl(fd, F_SETFD, FD_CLOEXEC) || fcntl(fd, F_SETFL, O_NONBLOCK))) {
#endif
        socket_close(fd);
        return -1;
    }
    return fd;
}
static int bound(int f, int type, Addr addr) {
    int fd = nonblock(socket(family(f), type, 0)), one = 1;
    if (fd < 0)
        return -1;
    if (f)
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&one, sizeof one);
    if (type == SOCK_STREAM)
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
    if (bind(fd, &addr.sa, addrsize(f)) || (type == SOCK_STREAM && listen(fd, CONNECTIONS))) {
        socket_close(fd);
        return -1;
    }
    return fd;
}
static void connect_seed(void) {
    static int next;
    int i = nseeds ? next : 0;
    if (nseeds) next = (next + 1) % nseeds;
    Addr *addr = &seeds[i].addr;
    int f = addr->sa.sa_family == AF_INET6;
    int fd = nonblock(socket(family(f), SOCK_STREAM, 0));
    if (fd >= 0) {
        if (!connect(fd, &addr->sa, addrsize(f)) || socket_connecting()) {
            upstream = seeds[i].id;
            attach(streams, fd, f, addr);
            return;
        }
        socket_close(fd);
    }
    retry_at = now + 2000;
}
// Only a signed member announcing consent inside a verified tunnel may
// volunteer. The existing control handshake still authenticates the relay.
void volunteer(int i) {
    if (streams->active || now < retry_at || network->count < 3) return;
    seeds[0].addr = overlay(i);
    seeds[0].id = inner_seed = i;
    connect_seed(); // only one transient seed, never a configured dependency
}
void reset_controls(void) {
    for (int i = 0; i < slots; i++)
        if (streams[i].active) drop(streams + i);
    inner_seed = -1;
}
static void accept_hub(int f) {
    Addr addr = {0};
    socklen_t len = sizeof addr;
    int fd = nonblock(accept(listener[f], &addr.sa, &len));
    if (fd < 0)
        return;
    for (int i = 1; i < slots; i++)
        if (!streams[i].active) {
            attach(streams + i, fd, f, &addr);
            return;
        }
    socket_close(fd);
}
int send_udp(int f, Addr *a, const void *data, size_t len) {
    return udp[f] >= 0 && sendto(udp[f], data, len, 0, &a->sa, addrsize(f)) == (int)len;
}
static void incoming(int f) {
    for (int i = 0; i < 64; i++) {
        uint8_t b[2049];
        Addr a = {0};
        socklen_t sz = sizeof a;
        ssize_t n = recvfrom(udp[f], b, sizeof b, 0, &a.sa, &sz);
        if (n < 0)
            break;
        if (n == 0 || n > 2048)
            continue;
        if ((n == 32 || n == 33) && listener[f] >= 0) hub_udp(f, &a, b, n);
        if (local_id >= 0)
            node_udp(f, &a, b, n);
    }
}
// Seed addresses are hints. Pin each dial to one signed identity and
// use the existing AXIS stream login for both members and legacy hubs.
static Addr address(const char *text) {
    int f = strchr(text, ':') != NULL;
    Addr a = {0};
    a.sa.sa_family = family(f);
    *port(&a) = htons(HUB_PORT);
    CHECK(inet_pton(family(f), text, ipbytes(&a)) == 1 && valid_address(&a),
          "invalid transport address");
    for (int i = 0; i < network->count; i++)
        CHECK(strcmp(text, network->nodes[i].ip), "transport overlaps membership");
    return a;
}
static void seed_addresses(void) {
    for (int j = 0; j < options.nseed; j++) {
        const char *spec = options.seeds[j], *at = strchr(spec, '@');
        CHECK(at && at > spec, "use --seed MEMBER_IP@ADDRESS");
        int i = 0;
        for (; i < network->count; i++) {
            const char *ip = network->nodes[i].ip;
            if (strlen(ip) == (size_t)(at - spec) && !memcmp(ip, spec, at - spec)) break;
        }
        CHECK(i < network->count && i != local_id, "seed must be another signed member");
        seeds[nseeds].addr = address(at + 1);
        seeds[nseeds++].id = i;
    }
    if (network->hub)
        for (int f = 0; f < 2; f++)
            if (hubs[f].sa.sa_family) {
                seeds[nseeds].addr = hubs[f];
                seeds[nseeds++].id = network->count;
            }
}
void run_mesh(const Policy *p, int local, char *priv, const SigningKey *key, const uint8_t *hash) {
    network = p;
    local_id = local;
    digest = hash;
    relay = options.relay_only;
    identity_key = key;
    int server = local < 0;
    int dynamic = options.dynamic;
    Addr listen_at[2] = {0};
    if (server) memcpy(listen_at, hubs, sizeof hubs);
    else {
        seed_addresses();
        if (options.member) {
            for (int i = 0; i < p->count; i++)
                if (i != local && !strcmp(p->nodes[i].ip, options.member)) inner_seed = i;
            CHECK(inner_seed >= 0 && nseeds < SLOTS + FAMILIES, "expected another signed member");
            seeds[nseeds].addr = overlay(inner_seed);
            seeds[nseeds++].id = inner_seed;
        }
        if (options.assist) {
            Addr a = address(options.assist);
            listen_at[a.sa.sa_family == AF_INET6] = a;
        }
    }
    if (options.iface)
        CHECK(*options.iface && strlen(options.iface) < IFNAMSIZ, "invalid LAN interface");
    if (dynamic || options.iface)
        for (int i = 0; i < p->count; i++) unhex(members[i].key, p->nodes[i].key);
    slots = dynamic ? 1 + ((server || options.assist || options.share) ? CONNECTIONS : 0) : 0;
    if (dynamic) {
        streams = calloc(slots, sizeof *streams);
        CHECK(streams, "cannot allocate AXIS queues");
        streams->peer = -1;
#ifndef _WIN32
        signal(SIGPIPE, SIG_IGN);
#endif
    }
    if (options.filter_ip || (options.automatic && options.share)) filter_init(listen_at[0]);
    uint16_t lan_port = htons(42100);
    for (int f = 0; dynamic && f < 2; f++) {
        if (f && options.automatic && ipv4_only()) continue;
        Addr a = listen_at[f];
        int serving = a.sa.sa_family != 0;
        if (!serving) {
            if (server || relay) continue;
            a.sa.sa_family = family(f);
        }
        if (options.automatic) *port(&a) = htons(HUB_PORT);
        udp[f] = bound(f, SOCK_DGRAM, a);
        if (serving) {
            listener[f] = bound(f, SOCK_STREAM, a);
            CHECK(udp[f] >= 0 && listener[f] >= 0, "cannot bind relay address");
        }
        if (!f && options.iface) {
            socklen_t n = sizeof a;
            CHECK(!getsockname(udp[f], &a.sa, &n), "cannot determine discovery port");
            lan_port = *port(&a);
        }
    }
    if (server) {
        start_tunnel(NULL, priv);
        puts("AXIS Mesh hub ready");
    } else {
        randombytes(instance, 16);
        if (dynamic) ice_init();
        routes(p, local, priv, dynamic ? bridge_endpoint : NULL);
        if (options.share) {
            listener[0] = bound(0, SOCK_STREAM, overlay(local));
            CHECK(listener[0] >= 0, "cannot listen on member address");
        }
    }
    while (running()) {
        now = millis();
        int sync_fd = roster_poll();
        local = local_id;
        if (!server && dynamic) {
            if (nseeds && !streams->active && now >= retry_at) connect_seed();
            node_tick();
        }
        struct pollfd pf[CHANNELS + 2];
        int n = 0, delay = dynamic ? 50 : 500;
        for (int i = 0; i < slots; i++) {
            Stream *s = streams + i;
            if (s->active && (s->fail || now >= s->deadline))
                drop(s);
            if (s->active && s->due && now >= s->due) {
                send_udp(0, &s->idle_addr, s->delayed, 32);
                s->due = 0;
            }
            int flags = POLLIN;
            if (s->queued)
                flags |= POLLOUT;
            if (s->active && now >= s->tick) {
                axis_device_tick(&s->dev, ns(), emit, s);
                s->tick = now + 100;
            }
            pf[n++] = (struct pollfd){s->active ? s->fd : -1, flags, 0};
        }
        for (int f = 0; f < 2; f++) {
            pf[n++] = (struct pollfd){listener[f], POLLIN, 0};
            pf[n++] = (struct pollfd){udp[f], POLLIN, 0};
        }
        if (!server && dynamic)
            for (int i = 0; i < p->count; i++)
                pf[n++] = (struct pollfd){tunnel_fd(i), POLLIN, 0};
        int discovery = n;
        pf[n++] = (struct pollfd){lan_poll(p, local, hash, lan_port), POLLIN, 0};
        int sync = -1;
        if (options.automatic) {
            sync = n;
            pf[n++] = (struct pollfd){sync_fd, POLLIN, 0};
        }
#ifdef AXIS_PACKET_FLOW
        extern void flow_poll(struct pollfd *);
        flow_poll(pf+n);
        n += 2;
#endif
        if (poll(pf, n, delay) < 0) {
            CHECK(errno == EINTR, "poll failed");
            continue;
        }
        now = millis();
        if (pf[discovery].revents & POLLIN) lan_receive(p, local, hash, instance, dynamic);
        for (int i = 0; i < slots; i++) {
            Stream *s = streams + i;
            if (s->active && !s->fail && pf[i].revents)
                process(s, pf[i].revents);
        }
        for (int f = 0; f < 2; f++) {
            if (pf[slots + 2 * f].revents & POLLIN)
                accept_hub(f);
            if (pf[slots + 2 * f + 1].revents & POLLIN)
                incoming(f);
        }
        if (!server && dynamic)
            for (int i = 0; i < p->count; i++)
                if (pf[slots + 4 + i].revents & POLLIN)
                    outgoing(i);
        // A new roster can change indexes. Consume the old poll set first.
        if (sync >= 0 && pf[sync].revents & POLLIN) {
            roster_receive();
            local = local_id;
        }
    }
#ifndef AXIS_PACKET_FLOW
    if (!server && dynamic) node_close();
#endif
}
#ifdef AXIS_PACKET_FLOW
void flow_transport_close(void) {
    if (streams) reset_controls();
    free(streams);
    streams = NULL;
    slots = nseeds = retry_at = 0;
    for (int f = 0; f < 2; f++) {
        if (udp[f] >= 0) socket_close(udp[f]);
        udp[f] = -1;
    }
    network = NULL;
    identity_key = NULL;
    digest = NULL;
    axis_wipe(members, sizeof members);
}
#endif
