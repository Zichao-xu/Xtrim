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
typedef struct { Addr source; int fd, primary, refusals; int64_t refused; } Local;
static Local uplinks[FAMILIES][ALTERNATES];
static int uplink_count[FAMILIES];
static int local_network = -1;
int connect_local_network(void) { return local_network; }
static Standby *alternatives[SLOTS][FAMILIES];
// Scan the slots actually used by this peer, not every possible interface
// for every packet. A removed address leaves a reusable slot.
static unsigned occupied[SLOTS][FAMILIES];
enum { ACTIVE_INTERVAL = INTERVAL/2 }; // two active checks per ordinary interval

// The only records eligible for a second path are already sealed data on
// a live connection. Keep at most one existing burst between path proofs.
typedef struct {
    struct { int64_t sent; size_t len; uint8_t data[MAX_WIRE]; } packet[WINDOW];
    unsigned head, count;
    int family;
} Recent;
static Recent *recent[SLOTS];

// The default socket of a selected exit is bound to its physical
// uplink. Never unbind it or send a probe through the exit itself.
static int pinned_socket(Addr *a) {
    if (!host->uplinks || !host->pin_link || !host->primary_link) return -1;
    for (int k=0; k<uplink_count[0]; k++) {
        Local *u = uplinks[0]+k;
        if (u->source.link != a->link || u->source.v4.sin_addr.s_addr != a->local.s_addr) continue;
        if (!a->auxiliary) return u->source.link == *host->primary_link ? udp[0] : -1;
        if (u->fd >= 0) return u->fd;
        int fd = member_udp(0);
        if (fd < 0) return -1;
        Addr local = {.v4.sin_family=AF_INET};
        local.v4.sin_addr = u->source.v4.sin_addr;
        if (!host->pin_link(fd,u->source.link) || !enable_pktinfo(fd,0) ||
            bind(fd,&local.sa,addrsize(0))) {
            socket_close(fd);
            return -1;
        }
        data_space(fd);
        return u->fd = fd;
    }
    return -1;
}

static void tagged(uint8_t b[100], int i, const uint8_t *nonce, int standby) {
    uint8_t msg[100];
    // A legacy peer ignores AXQ7. A second uplink must not displace its
    // active route as an ordinary change-of-address request would.
    memcpy(b, standby ? "AXQ7" : "AXQ6", 4);
    memcpy(b + 4, nonce, 32);
    randombytes(b + 36, 32);
    memcpy(msg, b, 68);
    memcpy(msg + 68, peers[i].key, 32);
    tag(b + 68, i, msg, sizeof msg);
}
static int tagged_probe(int i, int f, Addr *a, const uint8_t *nonce, int standby) {
    uint8_t b[100];
    tagged(b, i, nonce, standby);
    return check_send(f, a, b, sizeof b);
}
static void forget_uplinks(int closing) {
    for (int i=0; i<npeers; i++) {
        for (int f=0; f<FAMILIES; f++) {
            free(alternatives[i][f]);
            alternatives[i][f] = NULL;
            occupied[i][f] = 0;
        }
        free(recent[i]);
        recent[i] = NULL;
    }
    if (!closing) return; // roster edits retain active sockets
    for (int k=0; k<uplink_count[0]; k++)
        if (uplinks[0][k].fd >= 0) socket_close(uplinks[0][k].fd);
    memset(uplink_count,0,sizeof uplink_count);
    local_network = -1;
}
static int source_matches(int f, const Addr *path, const Addr *src) {
    if (path->link && path->link != src->link) return 0;
    return f ? !memcmp(&path->local6,&src->v6.sin6_addr,16)
             : path->local.s_addr == src->v4.sin_addr.s_addr;
}
static Local *local_uplink(int f, const Addr *path) {
    for (int j=0; j<uplink_count[f]; j++)
        if (source_matches(f,path,&uplinks[f][j].source)) return &uplinks[f][j];
    return NULL;
}
static int local_source(int f, const Addr *path) { return local_uplink(f,path) != NULL; }
static int same_route(Addr *a, Addr *b) {
    return equal(a,b) && (!host->uplinks || (a->link == b->link && a->auxiliary == b->auxiliary &&
           (a->sa.sa_family == AF_INET6 ? !memcmp(&a->local6,&b->local6,16)
                                        : a->local.s_addr == b->local.s_addr)));
}
static int scan_uplinks(void) {
    struct ifaddrs *list;
    if (getifaddrs(&list)) { local_network = -1; return 0; }
    int changed = 0, rebound = 0;
    local_network = 0;
    for (int f=0; f<FAMILIES; f++) {
        Local previous[ALTERNATES];
        int count = uplink_count[f], matched = 0;
        memcpy(previous,uplinks[f],sizeof previous);
        uplink_count[f] = 0;
        for (struct ifaddrs *it=list; udp[f]>=0 && it && uplink_count[f]<ALTERNATES; it=it->ifa_next) {
            if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != family(f) ||
                (it->ifa_flags & (IFF_UP|IFF_RUNNING|IFF_LOOPBACK)) != (IFF_UP|IFF_RUNNING)) continue;
            Addr src = {0};
            memcpy(&src.sa,it->ifa_addr,addrsize(f));
            if (!valid_address(&src) || (!f && inner_address(&src))) continue;
            local_network = 1;
#ifdef _WIN32
            src.link = it->index;
#else
            src.link = if_nametoindex(it->ifa_name);
#endif
            // Some mobile hosts list an address but withhold its interface
            // index. Keep it for unbound source matching. A missing index
            // must not invalidate the same verified path on every scan.
            int duplicate = 0;
            for (int k=0; k<uplink_count[f]; k++) {
                Addr *a = &uplinks[f][k].source;
                if (a->link == src.link && same_ip(a,&src)) { duplicate=1; break; }
            }
            if (duplicate) continue;
            Local *u = &uplinks[f][uplink_count[f]++];
            *u = (Local){.source=src, .fd=-1, .primary=!f && src.link && host->primary_link && src.link == *host->primary_link};
            for (int k=0; k<count; k++) {
                if (previous[k].source.link != src.link || !same_ip(&src,&previous[k].source)) continue;
                matched++;
                rebound |= u->primary != previous[k].primary;
                // Keep the proved auxiliary port across a default-route change.
                u->fd = previous[k].fd;
                u->refusals = previous[k].refusals;
                u->refused = previous[k].refused;
                previous[k].fd = -1;
                break;
            }
        }
        changed |= count != matched || matched != uplink_count[f];
        for (int k=0; k<count; k++)
            if (previous[k].fd >= 0) socket_close(previous[k].fd);
        for (int i=0; i<npeers; i++) {
            if (i == self) continue;
            Path *p = &links[i].paths[f];
            if ((!f && rebound && !p->endpoint.auxiliary) ||
                (has_source(f,&p->endpoint) && !local_source(f,&p->endpoint))) {
                p->deadline = p->probe = p->pending_until = p->outstanding = 0;
                p->endpoint.auxiliary = p->endpoint.link = 0;
                memset(&p->endpoint.local6,0,sizeof p->endpoint.local6);
            }
            for (unsigned j=0; j<occupied[i][f]; j++) {
                Standby *s = alternatives[i][f]+j;
                if (s->addr.link && ((!f && rebound && !s->addr.auxiliary) ||
                    !local_source(f,&s->addr))) *s = (Standby){0};
            }
        }
    }
    freeifaddrs(list);
    return rebound || changed;
}
static int usable_standby(const Standby *s) {
    return s && s->proved && now < s->proved + NOTICE_MS + DEADLINE;
}
static Standby *standby_slot(int i, int f, Addr *a) {
    if (!alternatives[i][f] && !(alternatives[i][f] = calloc(ALTERNATES, sizeof(Standby)))) return NULL;
    Standby *slot = NULL;
    for (unsigned j=0; j<occupied[i][f]; j++) {
        Standby *s = alternatives[i][f]+j;
        if (same_route(&s->addr, a)) return s;
        if (!slot && (!s->addr.sa.sa_family || now >= s->used + LEASE)) slot = s;
    }
    if (!slot && occupied[i][f] < ALTERNATES) slot = alternatives[i][f]+occupied[i][f]++;
    if (slot) *slot = (Standby){.addr=*a, .used=now};
    return slot;
}
static void try_source(int i, int f, Path *p, Local *u, Addr a) {
    // Only an address with an actual interface can be a pinned alternative.
    if (!u->source.link || same_ip(&u->source,&a) || source_matches(f,&p->endpoint,&u->source)) return;
    if (f) {
        if (unique_local_v6(ipbytes(&a)) != unique_local_v6(ipbytes(&u->source))) return;
        a.local6 = u->source.v6.sin6_addr;
    } else a.local = u->source.v4.sin_addr;
    a.link = u->source.link;
    a.auxiliary = !f && host->primary_link && (!u->primary || u->fd >= 0);
    Standby *s = standby_slot(i,f,&a);
    if (s) s->used = now;
}
// A route can require a specific interface. Check only signed or previously
// proved endpoints. Each family keeps the same bounded candidate budget.
static void seed_uplinks(int i, int f, Path *p) {
    if (!host->uplinks || !pktinfo[f] || !uplink_count[f] || udp[f]<0) return;
    if (uplink_count[f] == 1 && now < p->expires) return;
    for (int j=-1; j<(f ? 1 : ALTERNATES); j++) {
        Addr a = {0};
        if (j < 0) a = p->last;
        else {
            a.sa.sa_family = family(f);
            memcpy(ipbytes(&a), f ? peers[i].v6 : peers[i].v4[j], f ? 16 : 4);
            *port(&a) = htons(peers[i].port);
        }
        if (!valid_address(&a) || !*port(&a) || (!f && inner_address(&a)) ||
            (now < p->expires && equal(&a,&p->endpoint))) continue;
        if (f && !global_v6(ipbytes(&a)) && !unique_local_v6(ipbytes(&a))) continue;
        for (int k=0; k<uplink_count[f]; k++) {
            Local *u = uplinks[f]+k;
            if (f || peer_from_v4(ipbytes(&a),u->source.v4.sin_addr)) try_source(i,f,p,u,a);
        }
    }
}
static void check_standby(int i, Standby *s) {
    if (now < s->next) return;
    int f = s->addr.sa.sa_family == AF_INET6;
    Local *u = local_uplink(f,&s->addr);
    if (u && now < u->refused) { s->next = u->refused; return; }
    // A lost warm check gets another chance within the proof lifetime.
    // Link-up can precede the route or the source rule. Use the ordinary
    // probe cadence through the first check window, retaining every nonce.
    s->next = now + (usable_standby(s) || s->cursor < DEADLINE/INTERVAL ? INTERVAL :
                     s->cursor >= BACKOFF_AFTER ? LEASE : DEADLINE);
    Challenge *check = &s->checks[s->cursor++ % (DEADLINE/INTERVAL)];
    randombytes(check->nonce, sizeof check->nonce);
    check->sent = now;
    int sent = tagged_probe(i, f, &s->addr, check->nonce, 1);
    if (!u) return;
    // The system refused: there is no way out through this interface, for any member. On iOS a
    // refusal also fails what this socket sends next. The search for offline members would keep
    // refusing until the working path has lost its whole check window, so ask rarely.
    u->refused = sent ? 0 : now + (u->refusals < DEADLINE/INTERVAL ? DEADLINE : LEASE);
    u->refusals = sent ? 0 : u->refusals+1;
}
static void offered_uplink(int i, int f, Path *p, Addr *a, const uint8_t *nonce) {
    if (!f && inner_address(a)) return;
    if (host->uplinks) {
        if (!a->link || !local_source(f,a)) return;
    } else {
        // The OS owns our only uplink. An authenticated peer may have more
        // than one address. Reply and prove its return path exclusively on
        // the existing socket, without a bind, interface override or new fd.
        if (a->link || a->auxiliary || udp[f] < 0) return;
        memset(&a->local6,0,sizeof a->local6);
    }
    if (same_route(a,&p->endpoint)) {
        answer(i,f,p,a,nonce);
        return;
    }
    Standby *s = standby_slot(i,f,a);
    if (!s || now < s->answered) return;
    s->answered = now + INTERVAL;
    s->used = now;
    // This tuple already has its own per-interval bound. A different
    // NIC must not spend its response while an address is being replaced.
    send_answer(i,f,a,nonce);
    // An authenticated request proves identity, not the return route.
    check_standby(i,s);
}
static void maintain_uplinks(int i, int f, Path *p, int moved) {
    // Rebuild the local cross-product on changes and probe ticks only.
    if (host->uplinks && pktinfo[f] && uplink_count[f] > 1 && (moved || !occupied[i][f] || now >= p->probe) &&
        p->endpoint.sa.sa_family == family(f) && now < p->expires &&
        (p->proved || p->misses)) {
        for (int k=0; k<uplink_count[f]; k++) {
            Local *u = uplinks[f]+k;
            if (u->primary && !p->endpoint.link) continue;
            try_source(i,f,p,u,p->endpoint);
        }
    }
    for (unsigned j=0; j<occupied[i][f]; j++) {
        Standby *s = alternatives[i][f]+j;
        if (!s->addr.sa.sa_family) continue;
        if (same_route(&s->addr,&p->endpoint) || now >= s->used+LEASE) {
            *s = (Standby){0};
            continue;
        }
        if (moved && !usable_standby(s) && s->next > now+INTERVAL) s->next = s->cursor = 0;
        check_standby(i,s);
        if (usable_standby(s) && size_retry(&s->wire))
            size_test(i,f,&s->addr,&s->wire,s->wire.trial,s->rtt);
    }
}
static int overdue(const Path *p, int checks) {
    // A local RTT can round to zero. Allow one active check interval or
    // two measured RTTs, whichever is longer. Count only overdue probes,
    // not a second check that has just been sent.
    if (p->outstanding < checks) return 0;
    int64_t age = now - p->probes[p->outstanding-checks].sent;
    return age >= ACTIVE_INTERVAL && age > 2*p->rtt;
}
// Fast checks enable early copies, not a shorter failover window.
// Keep two ordinary intervals of silence before displacing a live
// path. This leaves the last interval for failover before proof expiry.
static int stalled(const Path *p) {
    return overdue(p,2) && now-p->proved >= 2*INTERVAL;
}
static Standby *best_standby(int i, int f) {
    Standby *best = NULL;
    const Path *p = &links[i].paths[f];
    unsigned missed = overdue(p,1) ? p->endpoint.link : 0;
    for (unsigned j=0; j<occupied[i][f]; j++) {
        Standby *s = alternatives[i][f]+j;
        if (!usable_standby(s)) continue;
        // Two addresses on one NIC share its failures. When a check is
        // overdue, prefer a proved independent NIC for the extra copy.
        if (missed && best && (s->addr.link == missed) != (best->addr.link == missed)) {
            if (s->addr.link != missed) best = s;
            continue;
        }
        // A remote interface may just have reappeared at a new address.
        // Prefer a fresh proof when the estimates differ by less than one
        // check interval. An older, slightly faster address may be gone.
        if (!best || s->rtt + ACTIVE_INTERVAL < best->rtt ||
            (s->rtt < best->rtt + ACTIVE_INTERVAL && s->proved > best->proved)) best = s;
    }
    return best;
}
static int send_record(int i, int f, Addr *a, WireSize *wire, double rtt, const void *data, size_t n) {
    // A negotiated repair envelope can exceed the ordinary UDP payload.
    // Both peers already support our two-part transport in this mode.
    if (n > 1500 - 40 - 8 && n <= MAX_WIRE && !memcmp(data,"XL2D",4))
        return send_halves(i,f,a,data,(unsigned)n);
    if (n > SMALL_WIRE && n <= MAX_WIRE) {
        size_test(i,f,a,wire,n,rtt);
        // A successful capped probe says nothing about a larger record.
        // Split it only after the peer has demonstrated support.
        if (wire->limited || (n > MAX_PROBE && now < wire->small_until))
            return send_halves(i,f,a,data,(unsigned)n);
    }
    return send_udp(f,a,data,n);
}
static void carry_recent(int i, int f, Standby *s) {
    Recent *r = recent[i];
    if (!r || !r->count || r->family != f) return;
    for (unsigned k=0; k<r->count; k++) {
        unsigned j = (r->head+WINDOW-r->count+k)%WINDOW;
        if (now-r->packet[j].sent > INTERVAL) continue;
        if (s) send_record(i,f,&s->addr,&s->wire,s->rtt,r->packet[j].data,r->packet[j].len);
        else ice_send(i,r->packet[j].data,r->packet[j].len);
    }
    r->count = 0;
}
static void remember_record(int i, int f, Path *p, const uint8_t *data, size_t n) {
    Standby *s = best_standby(i,f);
    if (n > MAX_WIRE || (!s && !(!f && host->ice && ice_direct(i)))) return;
    // Probe the alternate for actual large traffic. Never continue
    // sending full-size checks on an idle path after a transfer.
    if (s && n > SMALL_WIRE) size_test(i,f,&s->addr,&s->wire,n,s->rtt);
    if (!recent[i] && !(recent[i]=calloc(1,sizeof(Recent)))) return;
    Recent *r = recent[i];
    if (r->family != f) { r->family = f; r->count = 0; }
    if (overdue(p,1)) return; // already sent on both paths
    unsigned j = r->head;
    // Bound copies during a large send burst in one poll-loop clock tick.
    if (r->count == WINDOW && r->packet[j].sent == now) return;
    r->packet[j].sent = now;
    r->packet[j].len = n;
    memcpy(r->packet[j].data,data,n);
    r->head = (j+1)%WINDOW;
    if (r->count < WINDOW) r->count++;
    // More frequent checks only during traffic with a verified second
    // path. Two per interval fit inside the existing three-answer budget.
    if (!p->outstanding && p->probe > now+ACTIVE_INTERVAL) p->probe = now+ACTIVE_INTERVAL;
}
static void choose_uplink(int i, int f, Path *p) {
    Standby *s = best_standby(i,f);
    if (!s) {
        if (!f && host->ice && ice_direct(i)) {
            if (overdue(p,1)) carry_recent(i,f,NULL);
            return;
        }
        if (recent[i] && recent[i]->family == f) { free(recent[i]); recent[i]=NULL; }
        return;
    }
    if (overdue(p,1)) {
        // Two previously verified alternatives can fail together. Ask
        // which one still answers while the primary is being retried.
        // A pending check or a proof newer than the loss needs no repeat.
        int64_t missed = p->probes[p->outstanding-1].sent;
        for (unsigned j=0; occupied[i][f]>1 && j<occupied[i][f]; j++) {
            Standby *other = alternatives[i][f]+j;
            if (!usable_standby(other) || other->cursor || other->proved >= missed) continue;
            other->next = now;
            check_standby(i,other);
        }
        carry_recent(i,f,s);
    }
    int live = now < p->deadline && now < p->expires;
    // A warm standby may carry an extra copy immediately. Its sparse
    // checks must not displace a more recently proved live endpoint.
    if (live && (s->proved <= p->proved || (!stalled(p) && p->rtt < s->rtt + INTERVAL))) return;
    printf("%s IPv%d uplink decision: %s, proof age %lld ms, RTT %.1f to %.1f ms\n",
           peers[i].inner, f ? 6 : 4, !live ? "expired" : stalled(p) ? "stalled" : "latency",
           (long long)(now-p->proved), p->rtt, s->rtt);
    carry_recent(i,f,s);
    Standby old = {.addr=p->endpoint, .used=now, .next=now+INTERVAL, .wire=p->wire};
    // A standby may still be usable even though its last reply predates
    // the peer's renumbering. Trying it must not roll back the newest
    // confirmed address pair used by TCP, the cache and introductions.
    int newer = !p->proved || s->proved > p->proved;
    Addr last = newer ? s->addr : p->last;
    int64_t proved = newer ? s->proved : p->proved;
    *p = (Path){.endpoint=s->addr, .last=last, .proved=proved, .rtt=s->rtt, .wire=s->wire,
                .expires=s->proved+LEASE, .deadline=s->proved+NOTICE_MS+DEADLINE};
    // A sparse standby proof cannot keep an active path alive for a
    // whole notice cycle. It now has the normal active probe cadence.
    if (p->deadline > now + DEADLINE) p->deadline = now + DEADLINE;
    p->last.link = 0;
    p->last.auxiliary = 0;
    // A disappearing device may have invalidated the local source. Do not
    // resurrect an unbound record as a second path on a multi-uplink host.
    if (!host->uplinks) memset(&old.addr.local6,0,sizeof old.addr.local6);
    *s = host->uplinks && !old.addr.link ? (Standby){0} : old;
    if (newer && host->verified) host->verified(i,f,&p->endpoint);
    printf("%s verified alternate uplink active\n",peers[i].inner);
}
static int uplink_input(int f, Addr *a, uint8_t *b, size_t n) {
    if (host->uplinks && !has_source(f,a)) return 0;
    for (int i=0; i<npeers; i++) {
        if (!alternatives[i][f]) continue;
        for (unsigned j=0; j<occupied[i][f]; j++) {
            Standby *s = alternatives[i][f]+j;
            if (!s->addr.sa.sa_family || !same_route(&s->addr,a)) continue;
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
                if (!size_control(i,f,a,&s->wire,b,n)) receive_half(i,f,b,n);
                return 1;
            }
            if (n==36 && !memcmp(b,"AXP3",4)) {
                answer(i,f,links[i].paths+f,&s->addr,b+4);
                return 1;
            }
            // The other direction may already have switched. Let Mesh
            // verify its repair frames on this proved tuple as on primary.
            if ((b[0]>=1 && b[0]<=6) || !memcmp(b,"AXK7",4) || !memcmp(b,"XL2",3)) {
                host->receive(i,b,n);
                return 1;
            }
        }
    }
    return 0;
}
