#include "transport.h"
#include <netinet/tcp.h>

#include <signal.h>

Member members[LIMIT];
const Policy *network;
const SigningKey *identity_key;
const uint8_t *digest;
uint8_t instance[16];
int local_id, relay, udp[2] = {-1, -1};
int64_t now;
Stream *streams;
static int listener[2] = {-1, -1}, slots;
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
    axis_device_free(&s->dev);
    close(s->fd);
    axis_wipe(s, sizeof *s);
    if (local_id >= 0) {
        retry_at = now + 2000;
        puts("Hub unavailable, retrying");
    }
}
static void attach(Stream *s, int fd, int f, Addr *addr) {
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    s->fd = fd;
    s->f = f;
    s->address = *addr;
    s->peer = -1;
    s->deadline = now + 5000;
    s->active = 1;
    if (axis_device_init(&s->dev, hub_private, local_id < 0 ? network->count : 1)) {
        s->fail = 1;
        return;
    }
    // E047 authenticates HELLO against the signed roster before responding.
    // Peer storage is already bounded and allocated by axis_device_init.
    if (local_id < 0) {
        for (int i = 0; i < network->count; i++)
            if (!axis_device_add_peer(&s->dev, members[i].key, psk[i], NULL)) {
                s->fail = 1;
                return;
            }
    } else {
        s->remote = axis_device_add_peer(&s->dev, hub_public, psk[network->count], &path);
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
        if (local_id >= 0 && out.len == AXIS_HS3_LEN && out.msg[0] == AXIS_MSG_CONF && s->peer == -1)
            axis_sha3(s->binding, out.msg, out.len);
        emit(s, &out);
        if (local_id < 0 && peer && !s->remote && type == AXIS_MSG_CONF) {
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
    if (local_id < 0)
        hub_frame(s, q + 8, b.len - 8);
    else
        node_frame(s, q + 8, b.len - 8);
    if (s->peer >= 0)
        s->deadline = now + (local_id < 0 ? 15000 : 8000);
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
        } else if (errno != EAGAIN && errno != EINTR) {
            s->fail = 1;
            return;
        }
    }
    if (!(events & POLLIN))
        return;
    for (int budget = 0; budget < 32 && !s->fail; budget++) {
        ssize_t r = recv(s->fd, s->input + s->used, sizeof s->input - s->used, 0);
        if (r <= 0) {
            if (!r || (errno != EAGAIN && errno != EINTR))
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
static int bound(int f, int type, Addr addr) {
    int fd = socket(family(f), type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0), one = 1;
    if (fd < 0)
        return -1;
    if (f)
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one);
    if (type == SOCK_STREAM)
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(fd, &addr.sa, addrsize(f)) || (type == SOCK_STREAM && listen(fd, CONNECTIONS))) {
        close(fd);
        return -1;
    }
    return fd;
}
static void connect_hub(void) {
    static int next;
    for (int i = 0; i < 2; i++) {
        int f = next;
        next ^= 1;
        if (!hubs[f].sa.sa_family)
            continue;
        int fd = socket(family(f), SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0)
            continue;
        if (!connect(fd, &hubs[f].sa, addrsize(f)) || errno == EINPROGRESS) {
            attach(streams, fd, f, hubs + f);
            return;
        }
        close(fd);
    }
    retry_at = now + 2000;
}
static void accept_hub(int f) {
    Addr addr = {0};
    socklen_t len = sizeof addr;
    int fd = accept4(listener[f], &addr.sa, &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0)
        return;
    for (int i = 0; i < slots; i++)
        if (!streams[i].active) {
            attach(streams + i, fd, f, &addr);
            return;
        }
    close(fd);
}
void send_udp(int f, Addr *a, const void *data, size_t len) {
    if (udp[f] >= 0)
        sendto(udp[f], data, len, 0, &a->sa, addrsize(f));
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
        if (local_id < 0)
            hub_udp(f, &a, b, n);
        else
            node_udp(f, &a, b, n);
    }
}
void wan(const Policy *p, int local, const char *priv, const SigningKey *key, const uint8_t *hash,
         int only) {
    network = p;
    local_id = local;
    digest = hash;
    relay = only;
    identity_key = key;
    int server = local < 0;
    slots = server ? CONNECTIONS : 1;
    streams = calloc(slots, sizeof *streams);
    CHECK(streams, "cannot allocate AXIS queues");
    for (int i = 0; i < p->count; i++) {
        unhex(members[i].key, p->nodes[i].key);
    }
    signal(SIGPIPE, SIG_IGN);
    if (!server)
        unhex(hub_private, priv);
    start_tunnel(server ? NULL : p->nodes + local, priv);
    for (int f = 0; f < 2; f++)
        if (hubs[f].sa.sa_family) {
            Addr a = {0};
            a.sa.sa_family = family(f);
            if (!relay)
                udp[f] = bound(f, SOCK_DGRAM, server ? hubs[f] : a);
            if (server) {
                listener[f] = bound(f, SOCK_STREAM, hubs[f]);
                CHECK(udp[f] >= 0 && listener[f] >= 0, "cannot bind signed hub address");
            }
        }
    if (server)
        puts("AXIS Mesh hub ready");
    else {
        randombytes(instance, 16);
        node_init();
    }
    while (running()) {
        now = millis();
        if (!server) {
            if (!streams->active && now >= retry_at)
                connect_hub();
            node_tick();
        }
        struct pollfd pf[CHANNELS];
        int n = 0, delay = 50;
        for (int i = 0; i < slots; i++) {
            Stream *s = streams + i;
            if (s->active && (s->fail || now >= s->deadline))
                drop(s);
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
        if (!server)
            for (int i = 0; i < p->count; i++)
                pf[n++] = (struct pollfd){tunnel_fd(i), POLLIN, 0};
        if (poll(pf, n, delay) < 0) {
            CHECK(errno == EINTR, "poll failed");
            continue;
        }
        now = millis();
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
        if (!server)
            for (int i = 0; i < p->count; i++)
                if (pf[slots + 4 + i].revents & POLLIN)
                    outgoing(i);
    }
}
