// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#include "paths.h"

// The seed forwards opaque offers. Each direction has its own key per boot
// pair. Sequence numbers survive seed reconnects and never reset on a hint.
typedef struct {
    uint8_t boot[16], key[32], keyed;
    uint64_t received;
    int64_t attempt;
    struct in_addr listening[2]; // one proved and one signed source
    int backoff, alternate;
} Remote;
static Remote remote[SLOTS];
static uint64_t serial;
static void offer_key(axis_aead *a, int i, const uint8_t *from, const uint8_t *to, int sender) {
    uint8_t label[64] = "AXIS candidate v1", key[32];
    label[31] = sender;
    memcpy(label + 32, from, 16);
    memcpy(label + 48, to, 16);
    axis_kdf(key, NULL, NULL, remote[i].key, label, sizeof label);
    CHECK(!axis_aead_init(a, key), "candidate key unavailable");
    axis_wipe(key, sizeof key);
}
static int paired_ice(int i) {
    if (!ice_allowed() || !host->paired_offer) return 0;
    if (host->turn) return connect_rtt(i) < 0 && connect_tcp_ready(i);
    return host->ice && (connect_rtt(i) >= 0 || connect_tcp_ready(i));
}
void connect_paired_offer(int i, const uint8_t *data, size_t n) {
    if (paired_ice(i)) ice_receive(i,data,n);
}
void offer(int i, const void *data, size_t n) {
    if (n && *(const uint8_t *)data == (host->turn ? 'R' : 'I') && paired_ice(i)) {
        host->paired_offer(i,data,n);
        return;
    }
    if (!remote[i].keyed) return;
    if (!relay.up || n > 1024 || i == relay.peer) return;
    uint8_t b[4 + 8 + 1024 + 16] = {0};
    ++serial;
    for (int j = 0; j < 8; j++) b[11-j] = serial >> (8*j);
    axis_aead a;
    offer_key(&a, i, host->instance, remote[i].boot, self);
    axis_aead_seal(&a, serial, NULL, 0, b + 12, data, n, b + 12 + n);
    axis_aead_wipe(&a);
    host->signal(i, b, 28 + n);
}

typedef struct {
    int fd, connecting, ready, step; // step 0: relay-signalled, otherwise private TCP
    struct in_addr initiator, listener; // only for a paired return after renumbering
    int outside; // across the internet: no hint for the local network
    int64_t expires, last_frame;
    size_t used, off, end;
    uint8_t request[35], input[4096], output[8192];
} Direct;
// A pending relay offer must not occupy the private path's slot.
static Direct *tcp[SLOTS], *lan[SLOTS];
static void release(Direct **slot) {
    Direct *p = *slot;
    if (!p) return;
    socket_close(p->fd);
    axis_wipe(p, sizeof *p);
    free(p);
    *slot = NULL;
}
static Direct *stream(Direct **slot, int fd) {
    Direct *p = *slot = calloc(1, sizeof *p);
    if (!p) { socket_close(fd); return NULL; }
    p->fd = fd;
    return p;
}
#include "private_tcp.h"
// Two dials met outside. It still has to prove the member, as on a private network.
void candidate_met(int i, int fd, int first) {
    if (tcp[i]) release(&tcp[i]);
    Direct *p = stream(&tcp[i], fd);
    if (!p) return;
    p->connecting = p->step = p->outside = 1;
    p->expires = now + 2 * NOTICE_MS;
    if (first && !tcp_challenge(i, p, 1, NULL)) release(&tcp[i]);
}
static void prepare(int i) {
    if (tcp[i]) return;
    int fd = nonblock(socket(AF_INET, SOCK_STREAM, 0));
    if (fd < 0) return;
    if (!protect(fd, 0)) { socket_close(fd); return; }
    Addr a = {0};
    a.sa.sa_family = AF_INET;
    socklen_t n = addrsize(0);
    if (bind(fd, &a.sa, n) || getsockname(fd, &a.sa, &n)) {
        socket_close(fd);
        return;
    }
    Direct *p = stream(&tcp[i], fd);
    if (!p) return;
    p->expires = now + 10000;
    p->request[0] = 'T';
    memcpy(p->request + 1, port(&a), 2);
    randombytes(p->request + 3, 32);
    offer(i, p->request, sizeof p->request);
}
static void start_offers(int i) {
    // The paired relay channel can carry ICE offers before any user
    // packets. A paired TCP stream can negotiate TURN on its own.
    if (!host->turn || (relay.up && !connect_reachable(i))) ice_start(i);
    if (i != relay.peer && !host->no_tcp_offer) prepare(i);
}
void candidate_start(int i, const uint8_t *boot, const uint8_t *key) {
    memcpy(remote[i].key, key, 32);
    remote[i].keyed = 1;
    if (memcmp(remote[i].boot, boot, 16)) {
        release(&tcp[i]);
        ice_close(i);
        remote[i].received = 0;
        memcpy(remote[i].boot, boot, 16);
    }
    start_offers(i);
}
void connect_signal(int i, uint8_t *b, size_t n) {
    if (!remote[i].keyed) return;
    if (n < 29 || n > 1052) return;
    uint64_t seq = 0;
    for (int j = 4; j < 12; j++) seq = (seq << 8) | b[j];
    if (seq <= remote[i].received) return;
    uint8_t data[1024];
    axis_aead a;
    offer_key(&a, i, remote[i].boot, host->instance, i);
    n -= 28;
    int err = axis_aead_open(&a, seq, NULL, 0, data, b + 12, n, b + 12 + n);
    axis_aead_wipe(&a);
    if (err) return;
    remote[i].received = seq;
    ice_receive(i, data, n);
    if (n == 35 && data[0] == 'T') {
        Direct *p = tcp[i];
        if (!p || p->connecting) return;
        Addr addr = {0};
        addr.v4.sin_family = AF_INET;
        memcpy(ipbytes(&addr), b, 4);
        memcpy(port(&addr), data + 1, 2);
        if (!usable_v4(ipbytes(&addr))) return;
        if (!valid_address(&addr) || ntohs(*port(&addr)) < 1024 || inner_address(&addr)) return;
        int one = 1;
        setsockopt(p->fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
        if (connect(p->fd, &addr.sa, addrsize(0)) && !socket_connecting()) { release(&tcp[i]); return; }
        p->connecting = 1;
        // Prove receipt of the encrypted one-time challenge on this socket.
        memcpy(p->output, data + 3, 32);
        p->end = 32;
    }
}
static int pump(int i, Direct *p) {
    if (!p->connecting) return 1;
    struct pollfd f = {p->fd, POLLIN | (p->end ? POLLOUT : 0), 0};
    if (poll(&f, 1, 0) <= 0) return 1;
    if (f.revents & (POLLHUP | POLLERR | POLLNVAL)) return 0;
    if (f.revents & POLLOUT) {
        ssize_t sent = send(p->fd, p->output + p->off, p->end - p->off, 0);
        if (sent < 0) return socket_again();
        p->off += sent;
        if (p->off == p->end) p->off = p->end = 0;
    }
    if (!(f.revents & POLLIN)) return 1;
    ssize_t r = recv(p->fd, p->input + p->used, sizeof p->input - p->used, 0);
    if (r <= 0) return r < 0 && (socket_again());
    p->used += r;
    size_t off = 0;
    if (!p->ready) {
        if (p->step) {
            if (p->used < sizeof(TcpProof)) return 1;
            if (!private_proof(i, p)) return 0;
            if (p->step == 3) { p->used = 0; return 1; } // waiting for the final answer
            Addr local = {0}, peer = {0};
            socklen_t len = addrsize(0);
            if (getsockname(p->fd,&local.sa,&len) || getpeername(p->fd,&peer.sa,&len)) return 0;
            peer.local = local.v4.sin_addr;
            *port(&peer) = htons(peers[i].port);
            if (!p->outside) candidate_stream_proved(i,&peer);
            remote[i].attempt = 0;
            off = sizeof(TcpProof);
        } else {
            if (p->used < 32) return 1;
            if (axis_ct_compare(p->input, p->request + 3, 32)) return 0;
            off = 32;
        }
        p->ready = 1;
        p->last_frame = now;
        printf("%s TCP direct\n", peers[i].inner);
    }
    while (p->used >= off + 2) {
        size_t len = p->input[off] * 256 + p->input[off + 1];
        if (!len || len > 2048) return 0;
        if (p->used < off + len + 2) break;
        p->last_frame = now;
        host->receive(i, p->input + off + 2, len);
        off += len + 2;
    }
    memmove(p->input, p->input + off, p->used - off);
    p->used -= off;
    return 1;
}
static void stream_tick(int i, Direct **slot, int direct) {
    Direct *p = *slot;
    if (!p) return;
    if ((!p->ready && (now >= p->expires || (!p->connecting && !relay.up))) || !pump(i, p)) {
        release(slot);
        return;
    }
    // A writable TCP socket can silently buffer data long after a route
    // disappears. Managed peers exchange notices even when apps are idle.
    // A proved stream has its own lifetime, independent of the channel
    // that introduced it. Retire it after two missed member notices.
    if (direct || (p->ready && now - p->last_frame >= 2 * NOTICE_MS)) {
        if (!direct) puts("TCP candidate silent, returning to discovery");
        release(slot);
    }
}
void candidate_tick(int i, int direct) {
    stream_tick(i, &lan[i], direct);
    stream_tick(i, &returning[i], direct);
    if (returning[i] && returning[i]->ready) {
        release(&lan[i]);
        lan[i] = returning[i];
        returning[i] = NULL;
    }
    stream_tick(i, &tcp[i], direct || (lan[i] && lan[i]->ready));
    // An explicit host range can negotiate its own backup while either
    // direct transport still works. Never wait for a relay to come up.
    ice_tick(i, (direct || connect_tcp_ready(i)) && !paired_ice(i));
}
static int queue_tcp(Direct *p, const void *b, size_t n) {
    if (!p || !p->ready || n > 2048 || p->end + n + 2 > sizeof p->output) return 0;
    p->output[p->end++] = n >> 8;
    p->output[p->end++] = n;
    memcpy(p->output + p->end, b, n);
    p->end += n;
    return 1;
}
int connect_tcp_ready(int i) {
    return i >= 0 && i < npeers && ((lan[i] && lan[i]->ready) || (tcp[i] && tcp[i]->ready));
}
int connect_alternate_ready(int i) {
    return connect_tcp_ready(i) || ice_direct(i);
}
int candidate_direct_send(int i, const void *b, size_t n) {
    if (ice_direct(i) && ice_send(i,b,n)) return 1;
    return queue_tcp(lan[i],b,n) || queue_tcp(tcp[i],b,n);
}
// Re-offer pending candidates without throwing away working TCP or ICE
// paths on other interfaces. Their own liveness checks retire dead lanes.
void candidate_refresh(void) {
    private_reset(1);
    ice_rebind();
    if (!relay.up) return;
    for (int i = 0; i < npeers; i++) {
        if (!remote[i].keyed || i == relay.peer) continue;
        if (tcp[i] && !tcp[i]->ready) release(&tcp[i]);
        start_offers(i);
    }
}
void candidate_close(void) {
    private_reset(0);
    for (int i = 0; i < npeers; i++) {
        release(&tcp[i]);
        ice_close(i);
        axis_wipe(&remote[i], sizeof remote[i]);
    }
}
