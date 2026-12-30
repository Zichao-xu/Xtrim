// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#pragma once
#ifndef _WIN32
#include <ifaddrs.h>
#endif

// Only a signed primary or an exact pair proved in this run may supply a
// listener. The UDP observation never chooses the TCP service port.
typedef struct { struct in_addr local; int fd, wanted; } Listener;
static Listener listeners[SLOTS]; // signed host plus one proved source per peer
static int nlisteners;
// Hold only a bounded number of unclassified first messages. A moved
// sender must prove the existing pair before receiving even a challenge.
static struct { int fd; Addr src; int64_t until; } arrivals[WINDOW];
static int narrivals;
static Direct *returning[SLOTS]; // pending proof cannot evict a working connection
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
// A life-long UDP outage must not make a live private stream forget
// the last address pair it proved. Never combine halves of two paths.
static int private_history(int i, Addr *seen) {
    if (!candidate_verified_v4(i,seen)) return 0;
    Addr source = private_addr(self);
    source.v4.sin_addr = seen->local;
    *port(seen) = htons(peers[i].port);
    return private_candidate(source) && private_candidate(*seen);
}
static int private_pairs(int i, Addr out[2]) {
    Addr local = private_addr(self), peer = private_addr(i), seen;
    int n = 0;
    if (private_history(i,&seen)) out[n++] = seen;
    peer.local = local.v4.sin_addr;
    if ((!n || peer.local.s_addr != seen.local.s_addr || !same_ip(&peer, &seen)) &&
        private_candidate(local) && private_candidate(peer)) out[n++] = peer;
    return n;
}
static int allowed_pair(int i, struct in_addr local, struct in_addr peer) {
    Addr pair[2];
    int count = private_pairs(i, pair);
    for (int k = 0; k < count; k++)
        if (pair[k].local.s_addr == local.s_addr && pair[k].v4.sin_addr.s_addr == peer.s_addr) return 1;
    return 0;
}
static int local_lan(struct in_addr local) {
    struct ifaddrs *list;
    if (getifaddrs(&list)) return 0;
    int found = 0;
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET ||
            (it->ifa_flags & (IFF_UP | IFF_RUNNING | IFF_LOOPBACK)) != (IFF_UP | IFF_RUNNING)) continue;
        uint32_t mask = ((struct sockaddr_in *)it->ifa_netmask)->sin_addr.s_addr;
        if (mask && mask != INADDR_BROADCAST &&
            ((struct sockaddr_in *)it->ifa_addr)->sin_addr.s_addr == local.s_addr) {
            found = 1;
            break;
        }
    }
    freeifaddrs(list);
    return found;
}
// Only the initiator may reselect its source. Require a single active LAN
// containing the original local address and the unchanged destination.
static int renewed_source(Addr *pair) {
    struct ifaddrs *list;
    if (getifaddrs(&list)) return 0;
    struct in_addr source = {0};
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET ||
            (it->ifa_flags & (IFF_UP|IFF_RUNNING|IFF_LOOPBACK)) != (IFF_UP|IFF_RUNNING)) continue;
        struct in_addr local = ((struct sockaddr_in *)it->ifa_addr)->sin_addr;
        uint32_t mask = ((struct sockaddr_in *)it->ifa_netmask)->sin_addr.s_addr;
        if (!mask || mask == INADDR_BROADCAST || ((local.s_addr ^ pair->local.s_addr) & mask) ||
            ((local.s_addr ^ pair->v4.sin_addr.s_addr) & mask)) continue;
        if (source.s_addr) { source.s_addr = 0; break; }
        source = local;
    }
    freeifaddrs(list);
    Addr local = private_addr(self);
    local.v4.sin_addr = source;
    if (!private_candidate(local) || !usable_v4(ipbytes(pair))) return 0;
    pair->local = source;
    return 1;
}

// This proves a route only. AXK7, including the normal signed pair exchange,
// is still required before installing an AXIS peer. Do not send identities or
// a stable token on a private address that may have been reassigned.
typedef struct { uint8_t kind[4], nonce[32], mac[32]; } TcpProof;
static int tcp_proof_tag(int i, TcpProof *q, const uint8_t *previous, int sending, uint8_t *out,
                         struct in_addr initiator, struct in_addr listener) {
    struct { uint8_t kind[4], network[48], from[32], to[32], last[32], nonce[32], endpoints[8]; } m = {0};
    memcpy(m.kind, q->kind, sizeof m.kind);
    memcpy(m.network, host->context, sizeof m.network);
    memcpy(m.from, peers[sending ? self : i].key, sizeof m.from);
    memcpy(m.to, peers[sending ? i : self].key, sizeof m.to);
    if (previous) memcpy(m.last, previous, sizeof m.last);
    memcpy(m.nonce, q->nonce, sizeof m.nonce);
    if (initiator.s_addr) {
        memcpy(m.endpoints,&initiator,4);
        memcpy(m.endpoints+4,&listener,4);
        return host->paired_tag && host->paired_tag(i,&m,sizeof m,out);
    }
    tag(out, i, (const uint8_t *)&m, sizeof m - sizeof m.endpoints);
    return 1;
}
static int tcp_challenge(int i, Direct *p, int step, const uint8_t *previous) {
    TcpProof q = {.kind = {'X','T','P','0' + step}};
    if (p->initiator.s_addr) q.kind[2] = 'R';
    randombytes(q.nonce, sizeof q.nonce);
    if (!tcp_proof_tag(i,&q,previous,1,q.mac,p->initiator,p->listener)) return 0;
    memcpy(p->request, q.nonce, sizeof q.nonce);
    memcpy(p->output, &q, sizeof q);
    p->end = sizeof q;
    p->step = step + 1;
    return 1;
}
static int private_proof(int i, Direct *p) {
    TcpProof q;
    memcpy(&q, p->input, sizeof q);
    if (p->end || memcmp(q.kind, p->initiator.s_addr ? "XTR" : "XTP", 3) || q.kind[3] != '0'+p->step) return 0;
    if (p->step < 3 && p->used != sizeof q) return 0;
    uint8_t expected[32];
    if (!tcp_proof_tag(i,&q,p->step == 1 ? NULL : p->request,0,expected,p->initiator,p->listener)) return 0;
    if (axis_ct_compare(expected, q.mac, sizeof expected)) return 0;
    if (p->step < 3) return tcp_challenge(i, p, p->step + 1, q.nonce);
    p->step = 4;
    return 1;
}
static void private_stream(int i, int fd, int dial, const Addr *moved) {
    Direct *p = stream(moved && !dial ? &returning[i] : &lan[i], fd);
    if (!p) return;
    p->connecting = 1;
    p->expires = now + PATH_CHECK_MS;
    p->step = 1;
    if (moved) {
        p->initiator = dial ? moved->local : moved->v4.sin_addr;
        p->listener = dial ? moved->v4.sin_addr : moved->local;
    }
    if (dial && !tcp_challenge(i,p,1,NULL)) release(&lan[i]);
}
static int private_open(Addr pair, int dial) {
    Addr local = private_addr(self);
    local.v4.sin_addr = pair.local;
    int fd = nonblock(socket(AF_INET, SOCK_STREAM, 0)), one = 1;
    if (fd < 0) return -1;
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
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
        if (connect(fd, &pair.sa, addrsize(0)) && !socket_connecting()) goto fail;
    } else if (listen(fd, WINDOW)) goto fail;
    return fd;
fail:
    socket_close(fd);
    return -1;
}
static int want_listener(Addr pair, int create) {
    for (int k = 0; k < nlisteners; k++)
        if (listeners[k].local.s_addr == pair.local.s_addr) {
            listeners[k].wanted = 1;
            return 1;
        }
    if (!create || nlisteners == SLOTS) return 0;
    int fd = private_open(pair, 0);
    if (fd < 0) return 0;
    listeners[nlisteners++] = (Listener){pair.local, fd, 1};
    return 1;
}
static int keep_stream(int i) {
    if (!lan[i]) return 0;
    if (lan[i]->step != 2) return 1;
    // Only compare identities if both connects actually succeeded.
    // An unanswered outbound SYN must not block a working inbound leg.
    Addr remote_addr = {0};
    socklen_t n = addrsize(0);
    return !getpeername(lan[i]->fd,&remote_addr.sa,&n) &&
           memcmp(peers[self].key,peers[i].key,32) >= 0;
}
static void private_accept(const Listener *server) {
    for (int j = 0; j < WINDOW && narrivals < WINDOW; j++) {
        Addr src = {0};
        socklen_t len = addrsize(0);
        int fd = nonblock(accept(server->fd, &src.sa, &len));
        if (fd < 0) break;
        if (!private_candidate(src) || !protect(fd,0)) {
            socket_close(fd);
            continue;
        }
        src.local = server->local;
        arrivals[narrivals].src = src;
        arrivals[narrivals].fd = fd;
        arrivals[narrivals++].until = now + PATH_CHECK_MS;
    }
}
static void accept_proofs(void) {
    for (int j = narrivals-1; j >= 0; j--) {
        int fd = arrivals[j].fd;
        Addr src = arrivals[j].src;
        TcpProof q;
        int n = recv(fd,(char *)&q,sizeof q,MSG_PEEK);
        if (now < arrivals[j].until && ((n < 0 && socket_again()) || (n > 0 && n < (int)sizeof q))) continue;
        int fresh = now < arrivals[j].until && n == sizeof q;
        arrivals[j] = arrivals[--narrivals];
        int moved = fresh && !memcmp(q.kind,"XTR1",4);
        int i = -1;
        if (fresh && (moved ? usable_v4(ipbytes(&src)) : !memcmp(q.kind,"XTP1",4))) {
            for (int k = 0; k < npeers; k++) {
                if (k == self) continue;
                if (moved) {
                    Addr seen;
                    uint8_t expected[32];
                    if (!private_history(k,&seen) || seen.local.s_addr != src.local.s_addr ||
                        !tcp_proof_tag(k,&q,NULL,0,expected,src.v4.sin_addr,src.local) ||
                        axis_ct_compare(expected,q.mac,32) || !same_lan_v4(&seen,&src)) continue;
                } else if (!allowed_pair(k,src.local,src.v4.sin_addr)) continue;
                if (i >= 0) { i = -1; break; }
                i = k;
            }
        }
        if (i < 0 || (moved ? returning[i] != NULL || connect_rtt(i) >= 0 || ice_direct(i)
                            : connect_reachable(i) || keep_stream(i)) ||
            !local_lan(src.local) || !peer_v4(ipbytes(&src),host->protect)) {
            socket_close(fd);
            continue;
        }
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
        if (!moved) release(&lan[i]);
        private_stream(i,fd,0,moved ? &src : NULL);
    }
}
void candidate_poll(void) {
    if (!host->private_tcp) return;
    for (int i = 0; i < npeers; i++) {
        if (i == self) continue;
        Remote *r = remote+i;
        if (connect_reachable(i)) {
            // Keep the exact confirmed source available if the other end
            // moves next. Never open a listener on an unproved new address.
            if (lan[i] && lan[i]->ready && host->private_tcp == PRIVATE_TCP_LISTEN && connect_rtt(i) < 0) {
                Addr pair;
                if (candidate_verified_v4(i,&pair) && !want_listener(pair,now >= r->attempt) && now >= r->attempt)
                    r->attempt = now + PATH_LEASE_MS;
            } else r->attempt = 0;
            r->backoff = r->alternate = 0;
            continue;
        }
        if (lan[i] || now < r->attempt) {
            for (int k=0; k<nlisteners; k++)
                if (listeners[k].local.s_addr == r->listening[0].s_addr ||
                    listeners[k].local.s_addr == r->listening[1].s_addr) listeners[k].wanted = 1;
            continue;
        }
        memset(r->listening,0,sizeof r->listening);
        Addr pairs[2];
        int count = private_pairs(i, pairs);
        int usable = 0, listening = 0;
        Addr moved = {0};
        for (int j = 0; j < count; j++) {
            Addr a = pairs[j];
            if (!peer_v4(ipbytes(&a),host->protect)) continue;
            if (!local_lan(a.local)) {
                if (!j && host->paired_tag && private_history(i,&a) && renewed_source(&a)) moved = a;
                continue;
            }
            if (host->private_tcp == PRIVATE_TCP_LISTEN && want_listener(a,1)) {
                r->listening[j] = a.local;
                listening = 1;
            }
            pairs[usable++] = a;
        }
        // The preferred dial races UDP immediately. If the responding
        // service port is occupied, dial back now; otherwise allow one
        // ordinary probe interval before racing the other direction.
        if (moved.local.s_addr && (!usable || !r->alternate)) {
            int fd = private_open(moved,1);
            r->alternate = 1;
            if (fd >= 0) private_stream(i,fd,1,&moved);
        } else if (usable && (!listening || r->backoff || memcmp(peers[self].key, peers[i].key, 32) < 0)) {
            int fd = private_open(pairs[r->alternate % usable], 1);
            r->alternate = !r->alternate;
            if (fd >= 0) private_stream(i,fd,1,NULL);
        }
        r->backoff = !r->backoff ? RETRY_MS :
            r->backoff >= PATH_LEASE_MS/2 ? PATH_LEASE_MS : 2 * r->backoff;
        r->attempt = now + r->backoff;
    }
    for (int k = nlisteners-1; k >= 0; k--) {
        Listener *s = listeners+k;
        if (!s->wanted) {
            socket_close(s->fd);
            *s = listeners[--nlisteners];
        } else {
            s->wanted = 0;
            private_accept(s);
        }
    }
    accept_proofs();
}
static void private_reset(int moved) {
    while (narrivals) socket_close(arrivals[--narrivals].fd);
    while (nlisteners) socket_close(listeners[--nlisteners].fd);
    for (int i = 0; i < npeers; i++) {
        remote[i].attempt = remote[i].backoff = remote[i].alternate = 0;
        release(&returning[i]);
        Direct *p = lan[i];
        if (!p) continue;
        Addr local = {0}, peer = {0};
        socklen_t len = addrsize(0);
        if (!moved || !p->ready || getsockname(p->fd,&local.sa,&len) || getpeername(p->fd,&peer.sa,&len) ||
            (!p->initiator.s_addr && !allowed_pair(i,local.v4.sin_addr,peer.v4.sin_addr)) ||
            !local_lan(local.v4.sin_addr) ||
            !peer_v4(ipbytes(&peer), host->protect) || !protect(p->fd, 0)) release(&lan[i]);
    }
}
