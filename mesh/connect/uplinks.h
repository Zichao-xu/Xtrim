// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#pragma once
// Small, independently proved alternatives on the same outer UDP socket.
// Remote address alone is ambiguous when two uplinks reach the same peer.
typedef struct {
    Addr addr;
    Challenge checks[DEADLINE/INTERVAL];
    unsigned cursor;
    int64_t next, proved, answered, used;
    double rtt;
    WireSize wire;
} Standby;
typedef struct { struct in_addr ip; unsigned link; int fd, primary; } Local;
static Local uplinks[ALTERNATES];
static int uplink_count;
static int local_network = -1;
int connect_local_network(void) { return local_network; }
static Standby *alternatives[SLOTS];

// The only records eligible for a second path are already sealed data on
// a live connection. Keep at most one existing burst between path proofs.
typedef struct {
    struct { int64_t sent; size_t len; uint8_t data[MAX_WIRE]; } packet[WINDOW];
    unsigned head, count;
} Recent;
static Recent *recent[SLOTS];

// The default socket of a selected exit is bound to its physical
// uplink. Never unbind it or send a probe through the exit itself.
static int pinned_socket(Addr *a) {
    if (!host->uplinks || !host->pin_link || !host->primary_link) return -1;
    for (int k=0; k<uplink_count; k++) {
        Local *u = uplinks+k;
        if (u->link != a->link || u->ip.s_addr != a->local.s_addr) continue;
        if (!a->auxiliary) return u->link == *host->primary_link ? udp[0] : -1;
        if (u->fd >= 0) return u->fd;
        int fd = member_udp(0);
        if (fd < 0) return -1;
        Addr local = {.v4.sin_family=AF_INET};
        local.v4.sin_addr = u->ip;
        if (!host->pin_link(fd,u->link) || !enable_pktinfo(fd) ||
            bind(fd,&local.sa,addrsize(0))) {
            socket_close(fd);
            return -1;
        }
        return u->fd = fd;
    }
    return -1;
}

static void tagged_probe(int i, int f, Addr *a, const uint8_t *nonce, int standby) {
    uint8_t b[100], msg[100];
    // A legacy peer ignores AXQ7. A second uplink must not displace its
    // active route as an ordinary change-of-address request would.
    memcpy(b, standby ? "AXQ7" : "AXQ6", 4);
    memcpy(b + 4, nonce, 32);
    randombytes(b + 36, 32);
    memcpy(msg, b, 68);
    memcpy(msg + 68, peers[i].key, 32);
    tag(b + 68, i, msg, sizeof msg);
    check_send(f, a, b, sizeof b);
}
static void forget_uplinks(int closing) {
    for (int i=0; i<npeers; i++) {
        free(alternatives[i]);
        alternatives[i] = NULL;
        free(recent[i]);
        recent[i] = NULL;
    }
    // Roster edits keep the sockets used by retained active paths.
    if (!closing) return;
    for (int k=0; k<uplink_count; k++)
        if (uplinks[k].fd >= 0) socket_close(uplinks[k].fd);
    uplink_count = 0;
    local_network = -1;
}
static int local_source(struct in_addr local, unsigned link) {
    for (int j=0; j<uplink_count; j++)
        if (uplinks[j].ip.s_addr == local.s_addr && (!link || uplinks[j].link == link)) return 1;
    return 0;
}
static int same_route(Addr *a, Addr *b) {
    return equal(a,b) && a->local.s_addr == b->local.s_addr &&
           a->link == b->link && a->auxiliary == b->auxiliary;
}
static int scan_uplinks(void) {
    struct ifaddrs *list;
    if (getifaddrs(&list)) { local_network = -1; return 0; }
    Local previous[ALTERNATES];
    int count = uplink_count, matched = 0, rebound = 0;
    memcpy(previous,uplinks,sizeof previous);
    uplink_count = 0;
    local_network = 0;
    for (struct ifaddrs *it = list; it && uplink_count < ALTERNATES; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask ||
            (it->ifa_flags & (IFF_UP|IFF_RUNNING|IFF_LOOPBACK)) != (IFF_UP|IFF_RUNNING)) continue;
        if (it->ifa_addr->sa_family == AF_INET6 && udp[1] >= 0) {
            Addr v6 = {.v6=*(struct sockaddr_in6 *)it->ifa_addr};
            if (valid_address(&v6)) local_network = 1;
        }
        if (it->ifa_addr->sa_family != AF_INET || udp[0] < 0) continue;
        Addr local = {.v4 = *(struct sockaddr_in *)it->ifa_addr};
        if (!valid_address(&local) || inner_address(&local)) continue;
        local_network = 1;
#ifdef _WIN32
        unsigned idx = it->index;
#else
        unsigned idx = if_nametoindex(it->ifa_name);
#endif
        if (!idx || local_source(local.v4.sin_addr,idx)) continue;
        Local *u = &uplinks[uplink_count++];
        *u = (Local){local.v4.sin_addr, idx, -1, host->primary_link && idx == *host->primary_link};
        for (int k=0; k<count; k++) {
            if (previous[k].ip.s_addr != u->ip.s_addr || previous[k].link != idx) continue;
            matched++;
            if (u->primary != previous[k].primary) rebound = 1;
            // This socket is already pinned. Keep its proven port while
            // the default socket moves, including on the new default NIC.
            u->fd = previous[k].fd;
            previous[k].fd = -1;
            break;
        }
    }
    freeifaddrs(list);
    for (int k=0; k<count; k++)
        if (previous[k].fd >= 0) socket_close(previous[k].fd);
    for (int i=0; i<npeers; i++) {
        if (i == self) continue;
        Path *p = links[i].paths;
        // A protected default socket and an auxiliary socket have different
        // source ports. Their proofs are not interchangeable after a rebind.
        if ((rebound && !p->endpoint.auxiliary) ||
            (p->endpoint.local.s_addr && !local_source(p->endpoint.local,p->endpoint.link))) {
            p->deadline = p->probe = p->pending_until = p->outstanding = 0;
            p->endpoint.auxiliary = 0;
            p->endpoint.link = p->endpoint.local.s_addr = 0;
        }
        for (int j=0; alternatives[i] && j<ALTERNATES; j++) {
            Standby *s = alternatives[i]+j;
            if (s->addr.link && ((rebound && !s->addr.auxiliary) ||
                !local_source(s->addr.local,s->addr.link))) *s = (Standby){0};
        }
    }
    return rebound || count != matched || matched != uplink_count;
}
static int usable_standby(const Standby *s) {
    return s && s->proved && now < s->proved + NOTICE_MS + DEADLINE;
}
static Standby *standby_slot(int i, Addr *a) {
    if (!alternatives[i] && !(alternatives[i] = calloc(ALTERNATES, sizeof(Standby)))) return NULL;
    Standby *slot = NULL;
    for (int j=0; j<ALTERNATES; j++) {
        Standby *s = alternatives[i]+j;
        if (same_route(&s->addr, a)) return s;
        if (!slot && (!s->addr.link || now >= s->used + LEASE)) slot = s;
    }
    if (slot) *slot = (Standby){.addr=*a, .used=now};
    return slot;
}
static void check_standby(int i, Standby *s) {
    if (now < s->next) return;
    // A lost warm check gets another chance within the proof lifetime.
    s->next = now + (usable_standby(s) ? INTERVAL : s->cursor >= BACKOFF_AFTER ? LEASE : DEADLINE);
    Challenge *check = &s->checks[s->cursor++ % (DEADLINE/INTERVAL)];
    randombytes(check->nonce, sizeof check->nonce);
    check->sent = now;
    tagged_probe(i, 0, &s->addr, check->nonce, 1);
}
static void offered_uplink(int i, Path *p, Addr *a, const uint8_t *nonce) {
    if (!host->uplinks || inner_address(a) || !a->link || !local_source(a->local,a->link)) return;
    if (same_route(a,&p->endpoint)) {
        answer(i,0,p,a,nonce);
        return;
    }
    Standby *s = standby_slot(i,a);
    if (!s || now < s->answered) return;
    s->answered = now + INTERVAL;
    s->used = now;
    answer(i,0,p,a,nonce);
    // An authenticated request proves identity, not the return route.
    check_standby(i,s);
}
static void maintain_uplinks(int i, Path *p, int moved) {
    if (!host->uplinks || !uplink_count || !pktinfo) return;
    if (uplink_count > 1 && p->endpoint.sa.sa_family == AF_INET && now < p->expires &&
        (p->proved || p->misses)) {
        for (int k=0; k<uplink_count; k++) {
            Local u = uplinks[k];
            if ((u.ip.s_addr == p->endpoint.local.s_addr && (!p->endpoint.link || u.link == p->endpoint.link)) ||
                u.ip.s_addr == p->endpoint.v4.sin_addr.s_addr) continue;
            if (host->primary_link && u.link == *host->primary_link && !p->endpoint.link) continue;
            Addr a = p->endpoint;
            a.link = u.link;
            a.local = u.ip;
            a.auxiliary = host->primary_link && (!u.primary || u.fd >= 0);
            Standby *s = standby_slot(i,&a);
            if (s) s->used = now;
        }
    }
    for (int j=0; alternatives[i] && j<ALTERNATES; j++) {
        Standby *s = alternatives[i]+j;
        if (!s->addr.link) continue;
        if (same_route(&s->addr,&p->endpoint) || now >= s->used+LEASE) {
            *s = (Standby){0};
            continue;
        }
        if (moved && !usable_standby(s)) s->next = 0;
        check_standby(i,s);
        if (usable_standby(s) && size_retry(&s->wire))
            size_test(i,0,&s->addr,&s->wire,s->wire.trial,s->rtt);
    }
}
static Standby *best_standby(int i) {
    Standby *best = NULL;
    for (int j=0; alternatives[i] && j<ALTERNATES; j++) {
        Standby *s = alternatives[i]+j;
        if (usable_standby(s) && (!best || s->rtt < best->rtt)) best = s;
    }
    return best;
}
static int overdue(const Path *p) {
    // Allow two measured round trips and at least one clock tick. A
    // single delayed reply need not evict the active path.
    return p->outstanding && now-p->probes[p->outstanding-1].sent > 2*p->rtt+1;
}
static int send_record(int i, int f, Addr *a, WireSize *wire, double rtt, const void *data, size_t n) {
    if (n > SMALL_WIRE && n <= MAX_WIRE) {
        size_test(i,f,a,wire,n,rtt);
        if (wire->limited) return send_halves(i,f,a,data,(unsigned)n);
    }
    return send_udp(f,a,data,n);
}
static void carry_recent(int i, Standby *s) {
    Recent *r = recent[i];
    if (!r || !r->count) return;
    for (unsigned k=0; k<r->count; k++) {
        unsigned j = (r->head+WINDOW-r->count+k)%WINDOW;
        if (now-r->packet[j].sent <= INTERVAL)
            send_record(i,0,&s->addr,&s->wire,s->rtt,r->packet[j].data,r->packet[j].len);
    }
    r->count = 0;
}
static void remember_record(int i, Path *p, const uint8_t *data, size_t n) {
    Standby *s = best_standby(i);
    if (n > MAX_WIRE || !s) return;
    // Probe the alternate for actual large traffic. Never continue
    // sending full-size checks on an idle path after a transfer.
    if (n > SMALL_WIRE) size_test(i,0,&s->addr,&s->wire,n,s->rtt);
    if (!recent[i] && !(recent[i]=calloc(1,sizeof(Recent)))) return;
    Recent *r = recent[i];
    if (overdue(p)) return; // already sent on both paths
    unsigned j = r->head;
    r->packet[j].sent = now;
    r->packet[j].len = n;
    memcpy(r->packet[j].data,data,n);
    r->head = (j+1)%WINDOW;
    if (r->count < WINDOW) r->count++;
    // More frequent checks only during traffic with a verified second
    // path. Two per interval fit inside the existing three-answer budget.
    if (!p->outstanding && p->probe > now+INTERVAL/2) p->probe = now+INTERVAL/2;
}
static void choose_uplink(int i, Path *p) {
    Standby *s = best_standby(i);
    if (!s) {
        if (recent[i]) { free(recent[i]); recent[i]=NULL; }
        return;
    }
    if (overdue(p)) carry_recent(i,s);
    int live = now < p->deadline && now < p->expires;
    if (live && (p->misses < 2 || !overdue(p)) && p->rtt < s->rtt + INTERVAL) return;
    carry_recent(i,s);
    Standby old = {.addr=p->endpoint, .used=now, .next=now+INTERVAL, .wire=p->wire};
    *p = (Path){.endpoint=s->addr, .last=s->addr, .proved=s->proved, .rtt=s->rtt, .wire=s->wire,
                .expires=s->proved+LEASE, .deadline=s->proved+NOTICE_MS+DEADLINE};
    p->last.link = p->last.local.s_addr = 0;
    p->last.auxiliary = 0;
    *s = old;
    if (host->verified) host->verified(i,0,&p->endpoint);
    printf("%s verified alternate uplink active\n",peers[i].inner);
}
static int uplink_input(Addr *a, uint8_t *b, size_t n) {
    if (!host->uplinks || !a->local.s_addr) return 0;
    for (int i=0; i<npeers; i++) {
        if (!alternatives[i]) continue;
        for (int j=0; j<ALTERNATES; j++) {
            Standby *s = alternatives[i]+j;
            if (!s->addr.link || !same_route(&s->addr,a)) continue;
            if (n==68 && !memcmp(b,"AXR3",4)) {
                Challenge *check = NULL;
                for (int k=0; k<DEADLINE/INTERVAL; k++) {
                    Challenge *q = s->checks+k;
                    if (q->sent && now < q->sent+DEADLINE && !memcmp(b+4,q->nonce,32)) {
                        check=q;
                        break;
                    }
                }
                if (!check) continue;
                uint8_t msg[sizeof host->context+64];
                size_t o = sizeof host->context;
                memcpy(msg,host->context,o);
                memcpy(msg+o,peers[self].key,32);
                memcpy(msg+o+32,check->nonce,32);
                if (!valid_tag(b+36,i,msg,sizeof msg)) continue;
                s->rtt = now - check->sent;
                s->proved = s->used = now;
                s->cursor = 0;
                memset(s->checks,0,sizeof s->checks);
                s->next = now + NOTICE_MS;
                return 1;
            }
            if (!usable_standby(s)) continue;
            if (b[0]=='X' && b[1]=='M') {
                if (!size_control(i,0,a,&s->wire,b,n)) receive_half(i,0,b,n);
                return 1;
            }
            if (n==36 && !memcmp(b,"AXP3",4)) {
                answer(i,0,links[i].paths,&s->addr,b+4);
                return 1;
            }
            if ((b[0]>=1 && b[0]<=6) || !memcmp(b,"AXK7",4)) {
                host->receive(i,b,n);
                return 1;
            }
        }
    }
    return 0;
}
