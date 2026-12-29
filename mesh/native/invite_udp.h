// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Carry the same encrypted admission over bounded datagrams. A fresh
// return cookie binds a ticket-authenticated request to its source tuple.
enum {
    UPLOADS = (sizeof(Request) + BLOCK - 1) / BLOCK,
    DOWNLOADS = (sizeof box + BLOCK - 1) / BLOCK
};
typedef struct {
    uint8_t mac[32], kind, index[2], salt[32], cookie[32], data[BLOCK];
} JoinPacket;
enum { JOIN_HEADER = offsetof(JoinPacket, data) };
_Static_assert(sizeof(JoinPacket) <= 1232 && DOWNLOADS <= UINT16_MAX, "invitation bounds");
typedef struct {
    uint8_t secret[32], have[UPLOADS];
    JoinPacket session;
    Request request;
    Addr peer;
} Upload;
static size_t upload_parts(const Ticket *t) { return (request_bytes(t)+BLOCK-1)/BLOCK; }
static int join_index(const JoinPacket *p) { return 256 * p->index[0] + p->index[1]; }
static size_t part_size(size_t size, int j) {
    size_t left = size - j * BLOCK;
    return left < BLOCK ? left : BLOCK;
}
static void join_mac(uint8_t mac[32], const Ticket *t, const JoinPacket *p, int n) {
    static const char domain[] = "AXIS invitation datagram v1";
    axis_hmac(mac, t->secret, 32, domain, sizeof domain, &p->kind, n - 32);
}
static void join_send(int fd, Addr *dst, const Ticket *t, JoinPacket *p, char kind, int j) {
    p->kind = kind;
    p->index[0] = j >> 8;
    p->index[1] = j;
    size_t n = JOIN_HEADER;
    if (kind == 'A') n += part_size(request_bytes(t), j);
    if (kind == 'D') n += part_size(sizeof box, j);
    join_mac(p->mac, t, p, n);
    if (dst) sendto(fd, (const char *)p, n, 0, &dst->sa, addrsize(dst->sa.sa_family == AF_INET6));
    else send(fd, (const char *)p, n, 0);
}
static int join_read(int fd, Addr *src, const Ticket *t, JoinPacket *out) {
    uint8_t raw[sizeof *out + 1], mac[32];
    socklen_t size = sizeof *src;
    int n = src ? recvfrom(fd, (char *)raw, sizeof raw, 0, &src->sa, &size)
                : recv(fd, (char *)raw, sizeof raw, 0);
    if (n < JOIN_HEADER || (size_t)n > sizeof *out) return 0;
    memcpy(out, raw, n);
    join_mac(mac, t, out, n);
    if (axis_ct_compare(mac, out->mac, 32)) return 0;
    int j = join_index(out);
    if (out->kind == 'A') return (size_t)j < upload_parts(t) && (size_t)n == JOIN_HEADER + part_size(request_bytes(t), j);
    if (out->kind == 'D') return j < DOWNLOADS && (size_t)n == JOIN_HEADER + part_size(sizeof box, j);
    return n == JOIN_HEADER && (out->kind == 'R' ? j < DOWNLOADS : !j);
}
static int join_socket(Addr *a, int server) {
    int f = a->sa.sa_family == AF_INET6;
    if (!valid_address(a)) return -1;
    int fd = nonblock(socket(family(f), SOCK_DGRAM, 0));
    if (fd < 0) return -1;
    if (bind(fd, &a->sa, addrsize(f))) {
        // Preserve same-host operation when the fixed port is occupied.
        Addr tmp = *a;
        *port(&tmp) = 0;
        if (!server && !bind(fd, &tmp.sa, addrsize(f))) return fd;
        socket_close(fd);
        return -1;
    }
    return fd;
}
static Addr join_addr(const Hints *h, int f, int hop) {
    Addr a = {0};
    a.sa.sa_family = family(f);
    memcpy(ipbytes(&a), f ? h->v6 : h->v4, f ? 16 : 4);
    *port(&a) = htons(hop ? ASSIST_PORT : SYNC_PORT);
    return a;
}
static int receive_application(int fd, const Ticket *t, Upload *u) {
    Addr a = {0};
    JoinPacket p;
    if (!join_read(fd, &a, t, &p) || !valid_address(&a) || !*port(&a)) return 0;
    uint8_t cookie[32];
    axis_hmac(cookie, u->secret, 32, &a, addrsize(a.sa.sa_family == AF_INET6), p.salt, 32);
    if (p.kind == 'H') {
        memcpy(p.cookie, cookie, 32);
        join_send(fd, &a, t, &p, 'C', 0);
        return 0;
    }
    if (p.kind != 'A' || axis_ct_compare(cookie, p.cookie, 32)) return 0;
    if (memcmp(u->session.cookie, cookie, 32)) {
        memset(u->have, 0, sizeof u->have);
        memcpy(&u->session, &p, JOIN_HEADER);
        u->peer = a;
    }
    int j = join_index(&p);
    memcpy((uint8_t *)&u->request + j * BLOCK, p.data, part_size(request_bytes(t), j));
    u->have[j] = 1;
    return !memchr(u->have, 0, upload_parts(t)) && !memcmp(u->request.salt, p.salt, 32);
}
// Only the proven source may pull the immutable ciphertext. Never sign
// again on retries. A missing final acknowledgement has ambiguous delivery.
static int send_roster(int fd, const Ticket *t, Upload *u) {
    JoinPacket *p = &u->session;
    int64_t deadline = millis() + 5000;
    uint8_t served[DOWNLOADS] = {0};
    int j = 0;
    for (;;) {
        if (!served[j]) { served[j] = 1; deadline = millis() + 5000; }
        memcpy(p->data, (uint8_t *)&box + j * BLOCK, part_size(sizeof box, j));
        join_send(fd, &u->peer, t, p, 'D', j);
        for (;;) {
            if (millis() >= deadline) return 0;
            struct pollfd event = {fd, POLLIN, 0};
            if (poll(&event, 1, 50) <= 0) continue;
            Addr src = {0};
            JoinPacket q;
            if (!join_read(fd, &src, t, &q) || !equal(&src, &u->peer) ||
                memcmp(p->salt, q.salt, 32) || axis_ct_compare(p->cookie, q.cookie, 32)) continue;
            if (q.kind == 'F') return 1;
            if (q.kind == 'A') { j = 0; break; }
            if (q.kind != 'R') continue;
            j = join_index(&q);
            break;
        }
    }
}
static int download_roster(int fd, const Ticket *t, const Request *r, JoinPacket *p) {
    uint8_t have[DOWNLOADS] = {0};
    int received = 0, cursor = 0;
    int64_t retry = 0, deadline = millis() + 5000;
    while (millis() < deadline) {
        if (millis() >= retry) {
            if (!received) {
                for (int j = 0; (size_t)j < upload_parts(t); j++) {
                    memcpy(p->data, (const uint8_t *)r + j * BLOCK, part_size(request_bytes(t), j));
                    join_send(fd, NULL, t, p, 'A', j);
                }
            } else {
                cursor = 0;
                for (int sent = 0; cursor < DOWNLOADS && sent < WINDOW; cursor++)
                    if (!have[cursor]) { join_send(fd, NULL, t, p, 'R', cursor); sent++; }
            }
            retry = millis() + RETRY_MS;
        }
        struct pollfd event = {fd, POLLIN, 0};
        if (poll(&event, 1, 50) <= 0) continue;
        JoinPacket q;
        if (!join_read(fd, NULL, t, &q) || q.kind != 'D' || memcmp(p->salt, q.salt, 32) ||
            axis_ct_compare(p->cookie, q.cookie, 32)) continue;
        int j = join_index(&q);
        if (have[j]) continue;
        memcpy((uint8_t *)&box + j * BLOCK, q.data, part_size(sizeof box, j));
        have[j] = 1;
        deadline = millis() + 5000;
        if (++received == DOWNLOADS) {
            if (!response_box(&b, r, t, 0)) return 0;
            for (int k = 0; k < WINDOW; k++) join_send(fd, NULL, t, p, 'F', 0);
            return 1;
        }
        if (received == 1) retry = 0;
        else {
            while (cursor < DOWNLOADS && have[cursor]) cursor++;
            if (cursor < DOWNLOADS) join_send(fd, NULL, t, p, 'R', cursor++);
        }
    }
    return 0;
}
