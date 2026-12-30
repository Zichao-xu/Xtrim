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
    int64_t answered[SLOTS], suggested[SLOTS][FAMILIES];
    uint8_t have[BLOCKS];
    Wire copy;
} sync_state = {.peer = -1};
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
    memset(sync_state.answered, 0, sizeof sync_state.answered);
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
static int shareable(Addr *a, int f) {
    return ntohs(*port(a)) >= 1024 && (f ? (ipbytes(a)[0] & 0xe0) == 0x20 : public_ipv4(a));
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
        if (!observed_peer(index, f, &a) || !shareable(&a, f)) return;
        memcpy(s.data, ipbytes(&a), bytes);
        memcpy(s.data + bytes, port(&a), 2);
        n += bytes + 2;
    }
    if (kind == 'D') {
        static Wire published;
        static uint64_t cached;
        if (cached != rev) { pack(&published, &b); cached = rev; }
        memcpy(s.data, (uint8_t *)&published + index * BLOCK, portion(index));
        n += portion(index);
    }
    struct sockaddr_in dest = member_addr(i);
    sync_mac(s.mac, i, &s, n);
    member_notice(i, 20 + 8 + n); // IPv4 + UDP + notice before sealing
#ifdef AXIS_PACKET_FLOW
    flow_notice(dest.sin_addr, &s, n);
#else
    sendto(sync_fd, (const char *)&s, n, 0, (struct sockaddr *)&dest, sizeof dest);
#endif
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
// At most one request per notice, regardless of roster size. Rotate helpers
// independently per missing member. Older peers ignore these optional kinds.
static void ask_member(void) {
    if (b.p.count < 3) return;
    for (int j = 0; j < b.p.count; j++) {
        int i = sync_state.missing;
        sync_state.missing = (i + 1) % b.p.count;
        if (i == current) continue;
        if (connect_rtt(i) >= 0) { sync_state.asked[i] = 0; continue; }
        if (now < sync_state.asked[i]) continue;
        for (int k = 0; k < b.p.count; k++) {
            int via = sync_state.via[i];
            sync_state.via[i] = (via + 1) % b.p.count;
            if (via == current || via == i || !has_pair(via) || connect_rtt(via) < 0) continue;
            sync_send(via, 'Q', version(b.p.version), i);
            sync_state.asked[i] = now + PATH_LEASE_MS;
            return;
        }
        return; // No direct pair can help any other missing member either.
    }
}
static void introduction(int sender, int other, int kind, const uint8_t *data, int len) {
    if (other >= b.p.count || other == sender || other == current) return;
    if (kind == 'Q' && !len && has_pair(other) && now >= sync_state.answered[sender]) {
        sync_state.answered[sender] = now + NOTICE_MS;
        for (int f = 0; f < FAMILIES; f++) {
            int offer = f ? '6' : '4';
            sync_send(sender, offer, version(b.p.version), other);
            sync_send(other, offer, version(b.p.version), sender);
        }
    } else if ((kind == '4' && len == 6) || (kind == '6' && len == 18)) {
        int f = kind == '6', bytes = len - 2;
        if (now < sync_state.suggested[other][f]) return;
        Addr a = {0};
        a.sa.sa_family = family(f);
        memcpy(ipbytes(&a), data, bytes);
        memcpy(port(&a), data + bytes, 2);
        if (!shareable(&a, f)) return;
        sync_state.suggested[other][f] = now + NOTICE_MS;
        connect_suggest(other, f, data, 0);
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
            if (s.kind == 'Q' || s.kind == '4' || s.kind == '6')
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
        if (s.kind == 'S' && n == HEADER && !options.share) volunteer(i);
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
