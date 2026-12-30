// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Gossip inside the encrypted member tunnel. A version notice triggers
// a pull. Only one bounded download exists, independent of sender count.
// The outer signature and the pinned administrator decide what is applied.
#include "transport.h"
#include "redemption.h"
enum {
    BLOCK = 1024, // same payload budget as candidate offers
    BLOCKS = (sizeof(Wire) + BLOCK - 1) / BLOCK
};
typedef struct {
    uint8_t mac[32], magic[4], kind, rev[8], block[2], data[BLOCK];
} Sync;
enum { HEADER = sizeof(Sync) - BLOCK };
static struct {
    int peer, received, cursor;
    uint64_t revision;
    int64_t notify, retry, expires;
    int missing, via[SLOTS];
    int64_t asked[SLOTS];
    int64_t offered[SLOTS];
    struct { int via; uint8_t nonce[16]; int64_t forwarded, answered; } contact[SLOTS];
    int64_t suggested[SLOTS][FAMILIES];
    struct { int other; int64_t at; } query[SLOTS];
    int observer, witness;
    struct { uint8_t endpoint[6]; int64_t until, reply; } mapping[SLOTS];
    int64_t observe_until;
    int changed;
    uint8_t moved[SLOTS];
    uint8_t have[BLOCKS];
    Wire copy;
} sync_state = {.peer = -1, .witness = -1};
// Only paired format 7 peers can advertise names. The signed directory
// remains immutable. Forget index-based state whenever membership changes.
typedef char Hostname[sizeof(((MemberInfo *)0)->name)];
static Hostname local_host, peer_host[SLOTS];
static uint8_t accepts_host[SLOTS];
const char *member_name(int i) {
    return peer_host[i][0] ? peer_host[i] : b.p.info[i].name;
}
static int valid_host(const uint8_t *s, size_t n) {
    if (!n || n >= sizeof(Hostname)) return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) return 0;
    }
    return 1;
}
static int heartbeat(int kind) { return kind == 'V' || kind == 'S' || kind == 'I'; }
static int sync_fd = -1;
static int helper = -1;
static int64_t helper_until;
// The former LAN discovery port is free. HUB_PORT is bound
// on all outer interfaces, including the local tunnel address.
#ifdef AXIS_PACKET_FLOW
#include "inner.h"
#else
enum { SYNC_PORT = HUB_PORT - 1 };
#endif

static void sync_reset(void) {
    if (sync_fd >= 0) socket_close(sync_fd);
    sync_fd = sync_state.peer = -1;
    sync_state.notify = 0;
    sync_state.missing = 0;
    memset(sync_state.via, 0, sizeof sync_state.via);
    memset(sync_state.asked, 0, sizeof sync_state.asked);
    memset(sync_state.offered, 0, sizeof sync_state.offered);
    memset(sync_state.contact, 0, sizeof sync_state.contact);
    sync_state.changed = 0;
    sync_state.observe_until = 0;
    sync_state.witness = -1;
    memset(sync_state.mapping,0,sizeof sync_state.mapping);
    memset(sync_state.query, 0, sizeof sync_state.query);
    memset(sync_state.moved, 0, sizeof sync_state.moved);
    memset(sync_state.suggested, 0, sizeof sync_state.suggested);
    memset(peer_host, 0, sizeof peer_host);
    memset(accepts_host, 0, sizeof accepts_host);
    helper = -1;
    unlink("invite-helper");
}
static size_t portion(int index) {
    size_t left = sizeof(Wire) - (size_t)index * BLOCK;
    return left < BLOCK ? left : BLOCK;
}
static struct sockaddr_in member_addr(int i) {
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(SYNC_PORT)};
    addr.sin_addr.s_addr = inet_addr(b.p.nodes[i].ip);
    return addr;
}
static void sync_mac(uint8_t *mac, int i, const Sync *s, size_t n) {
    const uint8_t *data = (const uint8_t *)s + 32;
    axis_hmac(mac, psk[i], 32, "AXIS sync v7", 12, data, n-32);
}
static int shareable(int target, int recipient, int f, Addr *a) {
    if (!observed_peer(target, f, a) || ntohs(*port(a)) < 1024) return 0;
    if (f) return global_v6(ipbytes(a));
    if (public_ipv4(a)) return 1;
    // Keep a private observation on the very LAN where both peers proved it.
    Addr to;
    return observed_peer(recipient, 0, &to) && same_lan_v4(a, &to);
}
static void sync_write(int i, Sync *s, size_t n) {
    struct sockaddr_in dest = member_addr(i);
    sync_mac(s->mac, i, s, n);
    member_notice(i, 20 + 8 + n); // IPv4 + UDP + notice before sealing
#ifdef AXIS_PACKET_FLOW
    flow_notice(dest.sin_addr, s, n);
#else
    sendto(sync_fd, (const char *)s, n, 0, (struct sockaddr *)&dest, sizeof dest);
#endif
}
// The owner authorized a gateway and the volunteer observed this same
// external address. Only that volunteer receives the proposed port.
void paired_mapping(const uint8_t endpoint[6]) {
    int i = sync_state.witness;
    if (!options.mapping || options.selected || i < 0 || i == current ||
        i >= b.p.count || now >= sync_state.offered[i] || !has_pair(i)) return;
    Sync s = {.magic={'A','X','S','6'}, .kind='M', .block={current>>8,current}};
    uint64_t rev = version(b.p.version);
    for (int j=0; j<8; j++) s.rev[j] = rev >> (8*j);
    memcpy(s.data,endpoint,6);
    sync_write(i,&s,HEADER+6);
}
// Carry only the ICE description over the paired tunnel. TURN account
// credentials stay local. Each end checks its own allowed range.
void paired_offer(int i, const void *data, size_t n) {
    if (!has_pair(i) || (!options.ice && !options.turn) || n > BLOCK) return;
    Sync s = {.magic = {'A','X','S','6'}, .kind = 'C'};
    uint64_t rev = version(b.p.version);
    for (int j = 0; j < 8; j++) s.rev[j] = rev >> (8*j);
    memcpy(s.data,data,n);
    sync_write(i,&s,HEADER+n);
    axis_wipe(&s,sizeof s);
}
static void sync_send(int i, int kind, uint64_t rev, int index) {
    if (!has_pair(i)) return;
    Sync s = {.magic = {'A','X','S','6'}, .kind = kind, .block = {index >> 8, index}};
    for (int j = 0; j < 8; j++) s.rev[j] = rev >> (8*j);
    size_t n = HEADER;
    // The otherwise unused heartbeat block index signals support. Older
    // peers accept index one but require a header-only notice.
    if (heartbeat(kind)) {
        s.block[1] = 1;
        if (accepts_host[i]) {
            size_t len = strlen(local_host);
            memcpy(s.data, local_host, len);
            n += len;
        }
    }
    if (kind == 'G') {
        memcpy(s.data, &notice, sizeof notice);
        n += sizeof notice;
    }
    // Never introduce a cached address. The recipient must still prove the
    // path independently before sending any member data to this endpoint.
    if (kind == '4' || kind == '6') {
        Addr a;
        int f = kind == '6', bytes = f ? 16 : 4;
        if (!shareable(index, i, f, &a)) return;
        memcpy(s.data, ipbytes(&a), bytes);
        memcpy(s.data + bytes, port(&a), 2);
        if (!f && options.share && index != i && now < sync_state.mapping[index].until &&
            !memcmp(s.data,sync_state.mapping[index].endpoint,4)) {
            s.kind = 'M';
            memcpy(s.data+4,sync_state.mapping[index].endpoint+4,2);
        }
        n += bytes + 2;
    }
    if (kind == 'D') {
        static Wire published;
        static uint64_t cached;
        if (cached != rev) { pack(&published, &b); cached = rev; }
        memcpy(s.data, (uint8_t *)&published + index * BLOCK, portion(index));
        n += portion(index);
    }
    sync_write(i,&s,n);
}
static void sync_request(void) {
    // Retry holes, then slide one slot per valid response. A partially
    // delivered burst must never leave the next burst waiting for timeout.
    sync_state.cursor = 0;
    int count = 0;
    while (sync_state.cursor < BLOCKS && count < WINDOW) {
        int j = sync_state.cursor++;
        if (sync_state.have[j]) continue;
        sync_send(sync_state.peer, 'R', sync_state.revision, j);
        count++;
    }
    sync_state.retry = millis() + RETRY_MS;
}
static void apply_update(int valid);
static void relay_tick(void);
// Across two private networks, never accept the helper's word alone.
// Only an already paired peer may answer a fresh question about its own
// address. The helper also checks that address against a live round trip.
// These small notices never relay application packets or grant a role.
_Static_assert(SLOTS <= 256, "one-byte member index");
typedef struct { uint8_t from, to, nonce[16], ip[4], proof[32]; } Contact;
static int private_leg(int i, Addr *a) {
    return observed_peer(i,0,a) && private_v4(ntohl(a->v4.sin_addr.s_addr)) &&
           private_v4(ntohl(a->local.s_addr)) && ntohs(*port(a)) == members[i].port;
}
static void contact_send(int via, int other, const uint8_t nonce[16], const struct in_addr *local) {
    Sync s = {.magic = {'A','X','S','6'}, .kind = 'P'};
    uint64_t rev = version(b.p.version);
    for (int j = 0; j < 8; j++) s.rev[j] = rev >> (8*j);
    Contact c = {.from=current, .to=other};
    memcpy(c.nonce,nonce,sizeof c.nonce);
    if (local) memcpy(c.ip,local,4);
    memcpy(s.data,&c,sizeof c);
    sync_mac(s.data+offsetof(Contact,proof),other,&s,HEADER+offsetof(Contact,proof));
    sync_write(via,&s,HEADER+sizeof c);
}
static void contact_receive(int sender, Sync *s) {
    Contact c;
    memcpy(&c,s->data,sizeof c);
    int src = c.from, dst = c.to;
    if (src >= b.p.count || dst >= b.p.count || src == dst || src == current) return;
    int reply = memcmp(c.ip,(uint8_t[4]){0},4) != 0;
    Addr peer, via;
    if (!private_leg(sender,&via)) return;
    if (dst != current) {
        if (src != sender || !has_pair(dst) || !private_leg(dst,&peer) || same_lan_v4(&peer,&via)) return;
        if (reply) {
            if (memcmp(c.ip,ipbytes(&via),4) || sync_state.query[dst].other != src ||
                now >= sync_state.query[dst].at + PATH_LEASE_MS) return;
        } else {
            if (now < sync_state.contact[src].forwarded) return;
            sync_state.contact[src].forwarded = now + NOTICE_MS;
            sync_state.query[src].other = dst;
            sync_state.query[src].at = now;
        }
        sync_write(dst,s,HEADER+sizeof c);
        return;
    }
    if (src == sender || !has_pair(src) || !connect_private_history(src)) return;
    uint8_t proof[32];
    sync_mac(proof,src,s,HEADER+offsetof(Contact,proof));
    if (axis_ct_compare(proof,c.proof,sizeof proof)) return;
    if (!reply) {
        if (now < sync_state.contact[src].answered) return;
        sync_state.contact[src].answered = now + NOTICE_MS;
        contact_send(sender,src,c.nonce,&via.local);
    } else if (now < sync_state.asked[src] && sync_state.contact[src].via == sender &&
               !axis_ct_compare(c.nonce,sync_state.contact[src].nonce,sizeof c.nonce)) {
        sync_state.contact[src].via = -1;
        connect_recheck_private(src,c.ip);
    }
}
// At most one request per notice, regardless of roster size. Rotate helpers
// independently per missing member. Older peers ignore these optional kinds.
static void ask_member(void) {
    if (b.p.count < 3) return;
    for (int j = 0; j < b.p.count; j++) {
        int i = sync_state.missing;
        sync_state.missing = (i + 1) % b.p.count;
        if (i == current) continue;
        if (connect_reachable(i)) { sync_state.asked[i] = 0; continue; }
        if (now < sync_state.asked[i]) continue;
        for (int k = 0; k < b.p.count; k++) {
            int via = sync_state.via[i];
            sync_state.via[i] = (via + 1) % b.p.count;
            if (via == current || via == i || !has_pair(via) || !connect_reachable(via)) continue;
            sync_send(via, 'Q', version(b.p.version), i);
            sync_state.asked[i] = now + PATH_LEASE_MS;
            Addr a;
            if (has_pair(i) && connect_private_history(i) && private_leg(via,&a)) {
                sync_state.contact[i].via = via;
                randombytes(sync_state.contact[i].nonce,sizeof sync_state.contact[i].nonce);
                contact_send(via,i,sync_state.contact[i].nonce,NULL);
            }
            return;
        }
        return; // No direct pair can help any other missing member either.
    }
}
static void introduce_pair(int left, int right, unsigned families) {
    uint64_t rev = version(b.p.version);
    for (int f = 0; f < FAMILIES; f++) {
        if (!(families & (1u << f))) continue;
        int offer = f ? '6' : '4';
        sync_send(left, offer, rev, right);
        sync_send(right, offer, rev, left);
    }
}
// A proof callback precedes installation of its new deadline. Coalesce
// changes here; send only a freshly observed tuple at the next notice.
void member_moved(int i, int f) {
    if (b.p.count >= 3 && has_pair(i) && now >= sync_state.suggested[i][f])
        sync_state.moved[i] |= 1u << f;
}
static int64_t requested(int sender, int other) {
    return sync_state.query[sender].other == other ? sync_state.query[sender].at : 0;
}
// One pair per notice, even when every address changes. Prefer a recent
// request, otherwise successive helpers choose different neighbors in roster order.
static void announce_change(void) {
    int count = b.p.count;
    for (int n = 0; n < count; n++) {
        int i = sync_state.changed;
        sync_state.changed = (i + 1) % count;
        unsigned families = sync_state.moved[i];
        if (!families) continue;
        sync_state.moved[i] = 0;
        if (!has_pair(i) || connect_rtt(i) < 0) continue;
        int to = -1;
        for (int k = 1; k < count; k++) {
            int j = (current + k) % count;
            if (j == i || !has_pair(j) || !connect_reachable(j)) continue;
            int64_t x = requested(j, i), y = requested(i, j), last = x > y ? x : y;
            int recent = last && now - last < PATH_LEASE_MS;
            if (!recent && to >= 0) continue;
            Addr a;
            int f = 0;
            while (f < FAMILIES && (!(families & (1u << f)) || !shareable(i, j, f, &a))) f++;
            if (f == FAMILIES) continue;
            // A reply to Q may still occupy the receiver's per-family slot.
            if (recent && now - last < NOTICE_MS) {
                sync_state.moved[i] = families;
                return;
            }
            to = j;
            if (recent) break;
        }
        if (to >= 0) introduce_pair(i, to, families);
        return;
    }
}
// A consenting volunteer can report our observed UDP address inside
// the paired tunnel even when its separate TCP relay stream is down.
static int outside_observer(int i, Addr *a) {
    if (!observed_peer(i,0,a)) return 0;
    if (public_ipv4(a)) return 1;
    // A private volunteer can witness only from beyond our explicitly
    // authorized on-link gateway, not from the owner's own LAN.
    struct in_addr router;
    return options.gateway && inet_pton(AF_INET,options.gateway,&router) == 1 &&
        private_v4(ntohl(router.s_addr)) && usable_v4((const uint8_t *)&router) &&
        private_v4(ntohl(a->local.s_addr)) && private_v4(ntohl(a->v4.sin_addr.s_addr)) &&
        !usable_v4(ipbytes(a));
}
static void request_observation(int i) {
    Addr a;
    if (!options.mapping || options.selected || now < sync_state.observe_until ||
        !outside_observer(i,&a)) return;
    sync_state.observer = i;
    sync_state.observe_until = now + NOTICE_MS;
    sync_send(i,'Q',version(b.p.version),current);
}
// A newly reachable volunteer may be the first one that can see both
// ends. Use the ordinary single-question budget at the next notice.
static void note_volunteer(int via) {
    if (!connect_reachable(via)) return;
    if (options.member) {
        if (via == inner_seed) sync_state.offered[via] = now + 3*NOTICE_MS;
        return;
    }
    if (now >= sync_state.offered[via]) {
        for (int i=0; i<b.p.count; i++) {
            if (i == current || i == via || connect_reachable(i)) continue;
            sync_state.asked[i] = 0;
            sync_state.via[i] = via;
        }
    }
    sync_state.offered[via] = now + 3*NOTICE_MS;
}
static void introduction(int sender, int other, int kind, const uint8_t *data, int len) {
    if (kind == 'Q' && !len && other == sender && options.share) {
        Addr a;
        if (now >= sync_state.mapping[sender].reply && shareable(sender,sender,0,&a)) {
            sync_state.mapping[sender].reply = now + NOTICE_MS;
            sync_send(sender,'4',version(b.p.version),sender);
        }
        return;
    }
    if (kind == '4' && len == 6 && other == current && sender == sync_state.observer &&
        now < sync_state.observe_until && options.mapping && !options.selected) {
        Addr outside = {.v4.sin_family=AF_INET}, via;
        memcpy(ipbytes(&outside),data,4);
        memcpy(port(&outside),data+4,2);
        if (ntohs(*port(&outside)) >= 1024 && outside_observer(sender,&via) &&
            (public_ipv4(&via) ? public_ipv4(&outside) :
              private_v4(ntohl(outside.v4.sin_addr.s_addr)) && !same_ip(&outside,&via) &&
              outside.v4.sin_addr.s_addr != via.local.s_addr && !usable_v4(ipbytes(&outside)))) {
            sync_state.observer = -1;
            if (sync_state.witness != sender) puts("Paired mapping witness confirmed");
            sync_state.witness = sender;
            connect_witness(data);
        }
        return;
    }
    if (kind == 'M' && len == 6 && other == sender && options.share) {
        Addr seen;
        if (data[4]*256u + data[5] < 1024 || !shareable(sender,sender,0,&seen) ||
            memcmp(data,ipbytes(&seen),4)) return;
        if (now >= sync_state.mapping[sender].until || memcmp(data,sync_state.mapping[sender].endpoint,6))
            member_moved(sender,0);
        memcpy(sync_state.mapping[sender].endpoint,data,6);
        sync_state.mapping[sender].until = now + 2*NOTICE_MS;
        return;
    }
    if (other >= b.p.count || other == sender || other == current) return;
    if (kind == 'Q' && !len && has_pair(other)) {
        if (sync_state.query[sender].at && now - sync_state.query[sender].at < NOTICE_MS) return;
        sync_state.query[sender].at = now;
        sync_state.query[sender].other = other;
        introduce_pair(sender, other, (1u << FAMILIES) - 1);
        if (options.share && connect_reachable(sender) && connect_reachable(other)) {
            sync_send(sender,'H',version(b.p.version),other);
            sync_send(other,'H',version(b.p.version),sender);
        }
    } else if (((kind == '4' || kind == 'M') && len == 6) || (kind == '6' && len == 18)) {
        int f = kind == '6', bytes = len - 2;
        int mapped = kind == 'M';
        if (mapped && (now >= sync_state.offered[sender] || connect_reachable(other))) return;
        if (now < sync_state.suggested[other][f]) return;
        Addr a = {0};
        a.sa.sa_family = family(f);
        memcpy(ipbytes(&a), data, bytes);
        memcpy(port(&a), data + bytes, 2);
        if (ntohs(*port(&a)) < 1024) return;
        if (f && !global_v6(data)) return;
        if (!f && !public_ipv4(&a)) {
            if (!private_v4(ntohl(a.v4.sin_addr.s_addr))) return;
            if (!connect_familiar_v4(other,data)) {
                // A new private address is acceptable only from a helper
                // on this same LAN, at the target's signed service port.
                Addr via;
                if ((!mapped && ntohs(*port(&a)) != members[other].port) ||
                    !observed_peer(sender,0,&via) || !usable_v4(data)) return;
                a.local = via.local;
                if (!same_lan_v4(&via,&a)) return;
            }
        }
        sync_state.suggested[other][f] = now + NOTICE_MS;
        connect_suggest(other, f, data, mapped);
    }
}
int roster_poll(void) {
    if (!options.automatic) return -1;
    int64_t t = millis();
    if (t >= sync_state.notify && !access("proposal", F_OK)) {
        struct stat st;
        if (!lstat("proposal", &st) && st.st_size == sizeof next) {
            read_exact("proposal", &next, sizeof next, 1);
            apply_update(1);
            unlink("proposal");
        }
    }
    if (sync_fd < 0) {
#ifndef AXIS_PACKET_FLOW
        struct sockaddr_in src = member_addr(current);
        int fd = member_udp(0);
        CHECK(fd >= 0 && !bind(fd, (struct sockaddr *)&src, sizeof src), "cannot bind membership sync");
        sync_fd = fd;
        sync_state.peer = -1;
#endif
    }
    if (options.invitations) relay_tick();
    if (helper >= 0 && t >= helper_until) {
        helper = -1;
        unlink("invite-helper");
    }
    if (t >= sync_state.notify) {
        if ((gethostname(local_host, sizeof local_host) ||
             !valid_host((uint8_t *)local_host, strnlen(local_host, sizeof local_host))))
            local_host[0] = 0;
        int ready = redemption_notice();
        announce_change();
        ask_member();
        for (int i = 0; i < b.p.count; i++) {
            if (i == current) continue;
            sync_send(i, options.invitations ? 'I' : options.share ? 'S' : 'V', version(b.p.version), 0);
            if (options.redeem) sync_send(i, ready ? 'G' : 'E', version(b.p.version), 0);
        }
        subnet_routes(&b.p, current); // the device may have moved to another network
        sync_state.notify = t + NOTICE_MS;
    }
    if (t >= sync_state.expires) sync_state.peer = -1;
    if (sync_state.peer >= 0 && t >= sync_state.retry) sync_request();
    return sync_fd;
}

void roster_receive(void) {
    for (int budget = 0; budget < WINDOW; budget++) {
        Sync s;
        struct sockaddr_in addr;
#ifdef AXIS_PACKET_FLOW
        if (budget) break;
        int n = flow_read_notice(&addr, &s, sizeof s);
#else
        socklen_t len = sizeof addr;
        int n = recvfrom(sync_fd, (char *)&s, sizeof s, 0, (struct sockaddr *)&addr, &len);
#endif
        if (n < 0) break;
        if (n < HEADER || addr.sin_port != htons(SYNC_PORT) || memcmp(s.magic, "AXS6", 4)) continue;
        int i = member_index(&b.p, inet_ntoa(addr.sin_addr));
        if (i < 0 || i == current || (!has_pair(i))) continue;
        uint8_t mac[32];
        sync_mac(mac, i, &s, n);
        if (axis_ct_compare(mac, s.mac, 32)) continue;
        uint64_t rev = 0, ours = version(b.p.version);
        for (int j = 7; j >= 0; j--) rev = (rev << 8) | s.rev[j];
        int j = 256 * s.block[0] + s.block[1];
        if (j >= BLOCKS || rev > INT64_MAX) continue;
        if (heartbeat(s.kind)) {
            size_t len = n - HEADER;
            if (j > 1 || (len && (!j || !valid_host(s.data, len)))) continue;
            member_heard(i);
            accepts_host[i] = j;
            if (rev == ours) {
                memcpy(peer_host[i], s.data, len);
                peer_host[i][len] = 0;
            }
            n = HEADER;
        }
        if (rev == ours) {
            if (s.kind == 'H' && n == HEADER && j < b.p.count && j != current && j != i)
                shared_volunteer(i,j);
            if (s.kind == 'P' && !j && n == HEADER+sizeof(Contact)) contact_receive(i,&s);
            if (s.kind == 'C' && !j && n > HEADER && (options.ice || options.turn))
                connect_paired_offer(i,s.data,n-HEADER);
            if (s.kind == 'Q' || s.kind == '4' || s.kind == '6' || s.kind == 'M')
                introduction(i, j, s.kind, s.data, n - HEADER);
            if (s.kind == 'E' && n == HEADER) note_offer(i);
            if (s.kind == 'G' && n == HEADER+sizeof(Ready) && pledged(&b.p) && designated(&b.p) == i &&
                !memcmp(s.data, b.p.delegation.grant.serial, 32) && access("confirmed", F_OK))
                local_record("confirmed", s.data, sizeof(Ready));
        }
        if (s.kind == 'I' && n == HEADER) {
            if (helper == i) helper_until = now + 3 * NOTICE_MS;
            if (!options.invitations && helper < 0) {
                int fd = open(".xtrim-invite-helper.tmp", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
                if (fd >= 0) {
                    int ok = write(fd, b.p.nodes[i].key, 65) == 65;
                    close(fd);
                    if (!ok || rename(".xtrim-invite-helper.tmp", "invite-helper")) unlink(".xtrim-invite-helper.tmp");
                    else { helper = i; helper_until = now + 3 * NOTICE_MS; }
                }
            }
            s.kind = 'S';
        }
        if (s.kind == 'S' && n == HEADER && !options.share) {
            if (rev == ours) note_volunteer(i);
            if (rev == ours && now < sync_state.offered[i] &&
                !(streams->active && streams->peer >= 0)) request_observation(i);
            volunteer(i);
        }
        if ((s.kind == 'V' || s.kind == 'S') && n == HEADER && rev > ours && sync_state.peer < 0) {
            sync_state.peer = i;
            sync_state.revision = rev;
            memset(sync_state.have, 0, sizeof sync_state.have);
            sync_state.received = 0;
            sync_state.expires = millis() + 5000; // same as control login
            sync_request();
        } else if (s.kind == 'R' && n == HEADER && rev == ours) {
            sync_send(i, 'D', ours, j);
        } else if (s.kind == 'D' && i == sync_state.peer && rev == sync_state.revision &&
                   (size_t)n == HEADER + portion(j) && !sync_state.have[j]) {
            memcpy((uint8_t *)&sync_state.copy + j * BLOCK, s.data, portion(j));
            sync_state.have[j] = 1;
            sync_state.expires = millis() + 5000;
            if (++sync_state.received == BLOCKS) {
                int decoded = unpack(&next, &sync_state.copy, sizeof(Wire));
                sync_state.peer = -1;
                apply_update(decoded);
                return;
            }
            while (sync_state.cursor < BLOCKS) {
                int k = sync_state.cursor++;
                if (sync_state.have[k]) continue;
                sync_send(i, 'R', rev, k);
                break;
            }
        }
    }

}
