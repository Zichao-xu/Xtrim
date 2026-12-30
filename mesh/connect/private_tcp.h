// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#pragma once
#ifndef _WIN32
#include <ifaddrs.h>
#endif

// Only a host that supplies signed primary addresses enables this path.
// The smaller identity dials. Both ends bind their exact private address;
// neither the wildcard, the tunnel, an observed source nor a cached hint
// can start a listener. No gateway mapping or firewall rule is requested.
static int private_listener = -1;
static Addr private_addr(int i) {
    Addr a = {.v4.sin_family = AF_INET};
    memcpy(ipbytes(&a), peers[i].v4[0], 4);
    *port(&a) = htons(peers[i].port);
    return a;
}
static int private_candidate(Addr a) {
    uint32_t ip = ntohl(a.v4.sin_addr.s_addr);
    // Exclude carrier NAT (100.64/10): only RFC 1918 is eligible.
    return private_v4(ip) && (ip >> 22) != 0x191 && ntohs(*port(&a)) >= 1024 && !inner_address(&a);
}
static int local_lan(Addr local) {
    struct ifaddrs *list;
    if (getifaddrs(&list)) return 0;
    int found = 0;
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET ||
            (it->ifa_flags & (IFF_UP | IFF_RUNNING | IFF_LOOPBACK)) != (IFF_UP | IFF_RUNNING)) continue;
        uint32_t mask = ((struct sockaddr_in *)it->ifa_netmask)->sin_addr.s_addr;
        if (mask && mask != INADDR_BROADCAST &&
            ((struct sockaddr_in *)it->ifa_addr)->sin_addr.s_addr == local.v4.sin_addr.s_addr) {
            found = 1;
            break;
        }
    }
    freeifaddrs(list);
    return found;
}

// This proves a route only. AXK7, including the normal signed pair exchange,
// is still required before installing an AXIS peer. Do not send identities or
// a stable token on a private address that may have been reassigned.
typedef struct { uint8_t kind[4], nonce[32], mac[32]; } TcpProof;
static void tcp_proof_tag(int i, TcpProof *q, const uint8_t *previous, int sending, uint8_t *out) {
    struct { uint8_t kind[4], network[48], from[32], to[32], last[32], nonce[32]; } m = {0};
    memcpy(m.kind, q->kind, sizeof m.kind);
    memcpy(m.network, host->context, sizeof m.network);
    memcpy(m.from, peers[sending ? self : i].key, sizeof m.from);
    memcpy(m.to, peers[sending ? i : self].key, sizeof m.to);
    if (previous) memcpy(m.last, previous, sizeof m.last);
    memcpy(m.nonce, q->nonce, sizeof m.nonce);
    tag(out, i, (const uint8_t *)&m, sizeof m);
}
static void tcp_challenge(int i, Direct *p, int step, const uint8_t *previous) {
    TcpProof q = {.kind = {'X','T','P','0' + step}};
    randombytes(q.nonce, sizeof q.nonce);
    tcp_proof_tag(i, &q, previous, 1, q.mac);
    memcpy(p->request, q.nonce, sizeof q.nonce);
    memcpy(p->output, &q, sizeof q);
    p->end = sizeof q;
    p->step = step + 1;
}
static int private_proof(int i, Direct *p) {
    TcpProof q;
    memcpy(&q, p->input, sizeof q);
    if (p->end || memcmp(q.kind, "XTP", 3) || q.kind[3] != '0'+p->step) return 0;
    if (p->step < 3 && p->used != sizeof q) return 0;
    uint8_t expected[32];
    tcp_proof_tag(i, &q, p->step == 1 ? NULL : p->request, 0, expected);
    if (axis_ct_compare(expected, q.mac, sizeof expected)) return 0;
    if (p->step < 3) tcp_challenge(i, p, p->step + 1, q.nonce);
    else p->step = 4;
    return 1;
}
static void private_stream(int i, int fd, int dial) {
    Direct *p = stream(i, fd);
    if (!p) return;
    p->connecting = 1;
    p->expires = now + PATH_CHECK_MS;
    p->step = 1;
    if (dial) tcp_challenge(i, p, 1, NULL);
}
static void private_open(int i, Addr local, int dial) {
    if (!local_lan(local) || !peer_v4(peers[i].v4[0], host->protect)) return;
    int fd = nonblock(socket(AF_INET, SOCK_STREAM, 0)), one = 1;
    if (fd < 0) return;
    if (!protect(fd, 0)) goto fail;
    if (dial) *port(&local) = 0;
    else {
#ifdef _WIN32
        setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&one, sizeof one);
#else
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#endif
    }
    if (bind(fd, &local.sa, addrsize(0))) goto fail;
    if (dial) {
        Addr dst = private_addr(i);
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
        if (connect(fd, &dst.sa, addrsize(0)) && !socket_connecting()) goto fail;
        private_stream(i, fd, 1);
    } else {
        if (listen(fd, WINDOW)) goto fail;
        private_listener = fd;
    }
    return;
fail:
    socket_close(fd);
}
static void private_accept(void) {
    for (int j = 0; j < WINDOW; j++) {
        Addr src = {0};
        socklen_t len = addrsize(0);
        int fd = nonblock(accept(private_listener, &src.sa, &len));
        if (fd < 0) break;
        int i = -1;
        for (int k = 0; k < npeers; k++) {
            if (k == self || memcmp(peers[k].v4[0], ipbytes(&src), 4)) continue;
            if (i >= 0) { i = -1; break; } // ambiguous private address
            i = k;
        }
        if (i < 0 || tcp[i] || connect_rtt(i) >= 0 || memcmp(peers[self].key, peers[i].key, 32) <= 0 ||
            !private_candidate(private_addr(i)) || !peer_v4(ipbytes(&src), host->protect) || !protect(fd, 0)) {
            socket_close(fd);
            continue;
        }
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
        private_stream(i, fd, 0);
    }
}
static void stop_listening(void) {
    if (private_listener >= 0) socket_close(private_listener);
    private_listener = -1;
}
void candidate_poll(void) {
    if (!host->private_tcp || host->no_tcp) return;
    Addr local = private_addr(self);
    if (!private_candidate(local)) return;
    int wanted = 0;
    for (int i = 0; i < npeers; i++) {
        if (i == self) continue;
        Remote *r = remote+i;
        if (connect_reachable(i)) {
            r->attempt = r->backoff = 0;
            continue;
        }
        if (tcp[i] || !private_candidate(private_addr(i))) continue;
        int order = memcmp(peers[self].key, peers[i].key, 32);
        if (!order) continue;
        if (!r->attempt) r->attempt = now + RETRY_MS;
        if (now < r->attempt) continue;
        if (order > 0) {
            wanted = 1;
            if (private_listener >= 0) continue;
        }
        r->backoff = !r->backoff ? RETRY_MS :
            r->backoff >= PATH_LEASE_MS/2 ? PATH_LEASE_MS : 2 * r->backoff;
        r->attempt = now + r->backoff;
        private_open(i, local, order < 0);
        if (order > 0 && private_listener >= 0) r->attempt = now;
    }
    if (!wanted) stop_listening();
    else if (private_listener >= 0) private_accept();
}
static void private_reset(int moved) {
    stop_listening();
    for (int i = 0; i < npeers; i++) {
        remote[i].attempt = remote[i].backoff = 0;
        Direct *p = tcp[i];
        if (!moved || !p || !p->step) continue;
        if (!p->ready || !local_lan(private_addr(self)) || !peer_v4(peers[i].v4[0], host->protect) ||
            !protect(p->fd, 0)) release(i);
    }
}
