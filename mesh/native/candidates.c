#include "transport.h"
#include <netinet/tcp.h>

// The seed forwards opaque offers. Each direction has its own key per boot
// pair. Sequence numbers survive seed reconnects and never reset on a hint.
typedef struct {
    uint8_t boot[16];
    uint64_t received;
} Remote;
static Remote remote[SLOTS];
static uint64_t serial;
static void offer_key(axis_aead *a, int i, const uint8_t *from, const uint8_t *to, int sender) {
    uint8_t label[64] = "AXIS candidate v1", key[32];
    label[31] = sender;
    memcpy(label + 32, from, 16);
    memcpy(label + 48, to, 16);
    axis_kdf(key, NULL, NULL, psk[i], label, sizeof label);
    CHECK(!axis_aead_init(a, key), "candidate key unavailable");
    axis_wipe(key, sizeof key);
}
void offer(int i, const void *data, size_t n) {
    if (!streams->active || streams->peer < 0 || n > 1024 || i == upstream) return;
    uint8_t b[32 + 4 + 8 + 1024 + 16] = {0};
    memcpy(b, members[i].key, 32);
    ++serial;
    for (int j = 0; j < 8; j++) b[43-j] = serial >> (8*j);
    axis_aead a;
    offer_key(&a, i, instance, remote[i].boot, local_id);
    axis_aead_seal(&a, serial, NULL, 0, b + 44, data, n, b + 44 + n);
    axis_aead_wipe(&a);
    queue(streams, 'X', b, 60 + n);
}

typedef struct {
    int fd, connecting, ready;
    int64_t expires;
    size_t used, off, end;
    uint8_t request[35], input[4096], output[8192];
} Direct;
static Direct *tcp[SLOTS];
static void release(int i) {
    Direct *p = tcp[i];
    if (!p) return;
    close(p->fd);
    axis_wipe(p, sizeof *p);
    free(p);
    tcp[i] = NULL;
}
static void prepare(int i) {
    if (tcp[i]) return;
    int fd = nonblock(socket(AF_INET, SOCK_STREAM, 0));
    if (fd < 0) return;
    Addr a = {0};
    a.sa.sa_family = AF_INET;
    socklen_t n = addrsize(0);
    if (bind(fd, &a.sa, n) || getsockname(fd, &a.sa, &n)) {
        close(fd);
        return;
    }
    Direct *p = tcp[i] = calloc(1, sizeof *p);
    CHECK(p, "TCP candidate allocation failed");
    p->fd = fd;
    p->expires = now + 10000;
    p->request[0] = 'T';
    memcpy(p->request + 1, port(&a), 2);
    randombytes(p->request + 3, 32);
    offer(i, p->request, sizeof p->request);
}
void candidate_start(int i, const uint8_t *boot) {
    if (memcmp(remote[i].boot, boot, 16)) {
        release(i);
        ice_close(i);
        derp_reset(i);
        remote[i].received = 0;
        memcpy(remote[i].boot, boot, 16);
    }
    if (!options.turn) ice_start(i);
    if (options.tcp && i != upstream) prepare(i);
}
void candidate_receive(int i, uint8_t *b, size_t n) {
    if (n < 29 || n > 1052) return;
    uint64_t seq = 0;
    for (int j = 4; j < 12; j++) seq = (seq << 8) | b[j];
    if (seq <= remote[i].received) return;
    uint8_t data[1024];
    axis_aead a;
    offer_key(&a, i, remote[i].boot, instance, i);
    n -= 28;
    int err = axis_aead_open(&a, seq, NULL, 0, data, b + 12, n, b + 12 + n);
    axis_aead_wipe(&a);
    if (err) return;
    remote[i].received = seq;
    if (n == 33 && *data == 'D') derp_bind(i, data + 1);
    else ice_receive(i, data, n);
    if (options.tcp && n == 35 && data[0] == 'T') {
        Direct *p = tcp[i];
        if (!p || p->connecting) return;
        Addr addr = {0};
        addr.v4.sin_family = AF_INET;
        memcpy(ipbytes(&addr), b, 4);
        memcpy(port(&addr), data + 1, 2);
        if (!valid_address(&addr) || ntohs(*port(&addr)) < 1024) return;
        for (int k = 0; k < network->count; k++)
            if (!strcmp(network->nodes[k].ip, inet_ntoa(addr.v4.sin_addr))) return;
        int one = 1;
        setsockopt(p->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        if (connect(p->fd, &addr.sa, addrsize(0)) && errno != EINPROGRESS) { release(i); return; }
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
        if (sent < 0) return errno == EAGAIN || errno == EINTR;
        p->off += sent;
        if (p->off == p->end) p->off = p->end = 0;
    }
    if (!(f.revents & POLLIN)) return 1;
    ssize_t r = recv(p->fd, p->input + p->used, sizeof p->input - p->used, 0);
    if (r <= 0) return r < 0 && (errno == EAGAIN || errno == EINTR);
    p->used += r;
    size_t off = 0;
    if (!p->ready) {
        if (p->used < 32) return 1;
        if (axis_ct_compare(p->input, p->request + 3, 32)) return 0;
        p->ready = 1;
        off = 32;
        printf("%s TCP direct\n", network->nodes[i].ip);
    }
    while (p->used >= off + 2) {
        size_t len = p->input[off] * 256 + p->input[off + 1];
        if (!len || len > 2048) return 0;
        if (p->used < off + len + 2) break;
        deliver(i, p->input + off + 2, len);
        off += len + 2;
    }
    memmove(p->input, p->input + off, p->used - off);
    p->used -= off;
    return 1;
}
void candidate_tick(int i, int direct) {
    Direct *p = tcp[i];
    derp_check(i, direct);
    ice_tick(i, direct || (p && p->ready));
    if (p && ((!p->ready && now >= p->expires) || !pump(i, p))) release(i);
}
int candidate_send(int i, uint8_t *b, size_t n) {
    Direct *p = tcp[i];
    if (!p || !p->ready || p->end + n + 2 > sizeof p->output) return ice_send(i, b, n) || derp_send(i, b, n);
    p->output[p->end++] = n >> 8;
    p->output[p->end++] = n;
    memcpy(p->output + p->end, b, n);
    p->end += n;
    return 1;
}
void candidate_close(void) {
    derp_close();
    for (int i = 0; i < network->count; i++) { release(i); ice_close(i); }
}
