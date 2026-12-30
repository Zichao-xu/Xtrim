// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#include "transport.h"


#include <signal.h>


Peer members[SLOTS];
const Policy *network;
const SigningKey *identity_key;
const uint8_t *digest;
uint8_t instance[16];
int local_id;
Stream *streams;
static int listener[2] = {-1, -1};
static int monitor = -1;
int slots, upstream = -1;
int inner_seed = -1; // the selected member, remapped on every verified roster change
static Addr overlay(int i) {
    Addr a = {0};
    a.v4.sin_family = AF_INET;
    a.v4.sin_port = htons(HUB_PORT);
    CHECK(inet_pton(AF_INET, network->nodes[i].ip, ipbytes(&a)) == 1, "invalid member address");
    return a;
}
static int64_t retry_at;
static int64_t shared_until;

int lookup(const uint8_t *key) {
    for (int i = 0; i < network->count; i++)
        if (!memcmp(key, members[i].key, 32))
            return i;
    return -1;
}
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
        connect_relay(-1, 0);
        connect_witness(NULL);
        if (!options.member) inner_seed = -1; // wait for a fresh offer
        shared_until = 0;
        retry_at = now + NOTICE_MS;
        puts("Seed unavailable, retrying");
    }
}
// A member can carry both tunnel traffic and control streams for the
// same peer. Separate those keys so a handshake cannot cross contexts.
static axis_dpeer *control_peer(Stream *s, int i, const axis_endpoint *ep) {
    const uint8_t *pub = members[i].key;
    if (!has_pair(i)) return NULL;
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
            if (i != local_id && has_pair(i) && !control_peer(s, i, NULL)) {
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
static int bound(Addr addr) {
    int fd = nonblock(socket(AF_INET, SOCK_STREAM, 0)), one = 1;
    if (fd < 0)
        return -1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
    if (bind(fd, &addr.sa, addrsize(0)) || listen(fd, CONNECTIONS)) {
        socket_close(fd);
        return -1;
    }
    return fd;
}
// The control stream runs inside this member's tunnel. Never spend a
// connection attempt on an unpaired member or reach a relay through itself.
static int relay_ready(int i) {
    return i >= 0 && i < network->count && i != local_id && !streams->active &&
           now >= retry_at && has_pair(i) && connect_reachable(i);
}
static void connect_seed(int i) {
    if (!relay_ready(i)) return;
    Addr addr = overlay(i);
    int fd = nonblock(socket(AF_INET, SOCK_STREAM, 0));
    if (fd >= 0) {
        if (!connect(fd, &addr.sa, addrsize(0)) || socket_connecting()) {
            upstream = inner_seed = i;
            connect_relay(upstream, 0);
            attach(streams, fd, 0, &addr);
            return;
        }
        socket_close(fd);
    }
    retry_at = now + NOTICE_MS;
}
// Only a signed member announcing consent inside a verified tunnel may
// volunteer. The existing control handshake still authenticates the relay.
void volunteer(int i) {
    if (!options.member && !options.share && network->count >= 3) connect_seed(i);
}
// Two members may hear different volunteers first. A fresh introduction
// from a volunteer reaching both ends lets them rendezvous on the same
// stream. Resolve competing offers in the common signed roster order.
void shared_volunteer(int via, int other) {
    if (options.member || options.share || !has_pair(via) || !connect_reachable(via) ||
        connect_reachable(other) || now < retry_at) return;
    if (streams->active && via != inner_seed) {
        if (now < shared_until && inner_seed < via) return;
        // A helper's suggestion must not displace a working relay flow.
        for (int i = 0; i < network->count; i++)
            if (i != local_id && member_path(i) == PATH_RELAY) return;
        drop(streams);
        retry_at = 0;
    }
    if (!streams->active) connect_seed(via);
    if (inner_seed == via) shared_until = now + PATH_LEASE_MS;
}
void reset_controls(const Policy *next) {
    for (int i = 0; i < slots; i++)
        if (streams[i].active) drop(streams + i);
    // Resolve --via-member by address once at startup. A reassigned IP
    // must not transfer a selection to a different admission.
    if (next && options.member && inner_seed >= 0) {
        inner_seed = retained(network, inner_seed, next);
        if (inner_seed < 0) puts("Selected relay withdrawn; automatic relay selection stays off");
    } else inner_seed = -1;
    upstream = -1;
    retry_at = shared_until = 0;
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
void run_mesh(const Policy *p, int local, char *priv, const SigningKey *key, const uint8_t *hash) {
    network = p;
    local_id = local;
    digest = hash;
    identity_key = key;
    if (options.member) {
        for (int i = 0; i < p->count; i++)
            if (i != local && !strcmp(p->nodes[i].ip, options.member)) inner_seed = i;
        CHECK(inner_seed >= 0, "expected another signed member");
    }
    slots = 1 + (options.share ? CONNECTIONS : 0);
    streams = calloc(slots, sizeof *streams);
    CHECK(streams, "cannot allocate queues");
    streams->peer = -1;
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    monitor = watch_network();
    if (monitor < 0) fprintf(stderr, "Network notifications unavailable; using path probes\n");
    if (options.share) filter_init();
    randombytes(instance, 16);
    node_open(local);
    routes(p, local, priv);
    if (options.share) {
        listener[0] = bound(overlay(local));
        CHECK(listener[0] >= 0, "cannot listen on member address");
    }
    while (running()) {
        now = millis();
        int sync_fd = roster_poll();
        local = local_id;
        if (options.member) connect_seed(inner_seed);
        node_tick();
        struct pollfd pf[CHANNELS + 3 + ALTERNATES];
        int n = 0, delay = 50;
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
        for (int i = 0; i < p->count; i++)
            pf[n++] = (struct pollfd){tunnel_fd(i), POLLIN, 0};
        int sync = n;
        pf[n++] = (struct pollfd){sync_fd, POLLIN, 0};
        int extra = connect_watches(pf + n);
        n += extra;
        int change = n;
        pf[n++] = (struct pollfd){monitor, POLLIN, 0};
#ifdef AXIS_PACKET_FLOW
        extern int flow_poll(struct pollfd *, int);
        delay = flow_poll(pf+n, delay);
        n += 2;
#elif defined(__APPLE__)
        // The session socket is idle until the controller releases Mesh.
        // Observe it alongside transport events, without a poll per packet.
        if (mesh_control_fd >= 0) pf[n++] = (struct pollfd){mesh_control_fd, POLLIN, 0};
#endif
        if (poll(pf, n, delay) < 0) {
            CHECK(errno == EINTR, "poll failed");
            continue;
        }
#if defined(__APPLE__) && !defined(AXIS_PACKET_FLOW)
        if (mesh_control_fd >= 0 && pf[n-1].revents) break;
#endif
        now = millis();
        connect_ready(pf + sync + 1, extra);
        if (pf[change].revents & POLLIN) network_event(monitor);
        for (int i = 0; i < slots; i++) {
            Stream *s = streams + i;
            if (s->active && !s->fail && pf[i].revents)
                process(s, pf[i].revents);
        }
        for (int f = 0; f < 2; f++) {
            if (pf[slots + 2 * f].revents & POLLIN)
                accept_hub(f);
            if (pf[slots + 2 * f + 1].revents & POLLIN)
                connect_read(f);
        }
        for (int i = 0; i < p->count; i++)
            if (pf[slots + 4 + i].revents & POLLIN)
                outgoing(i);
        // A new roster can change indexes. Consume the old poll set first.
        if (pf[sync].revents & POLLIN) {
            roster_receive();
            local = local_id;
        }
    }
#ifndef AXIS_PACKET_FLOW
    unwatch_network(monitor);
    node_close();
#endif
}
#ifdef AXIS_PACKET_FLOW
void flow_transport_close(void) {
    unwatch_network(monitor);
    monitor = -1;
    if (streams) reset_controls(NULL);
    free(streams);
    streams = NULL;
    slots = 0;
    network = NULL;
    identity_key = NULL;
    digest = NULL;
    axis_wipe(members, sizeof members);
}
#endif
