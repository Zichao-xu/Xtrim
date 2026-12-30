// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Exercise real notice selection, encoding and private address gates. No sockets.
#undef NDEBUG
#include <assert.h>
#include <ifaddrs.h>
#define observed_peer observed
#define connect_rtt latency
#define connect_suggest suggest
#define connect_private_history private_history_stub
#define connect_recheck_private recheck_stub
#include "paths.h"
#include "transport.h"
typedef struct { Policy p; uint8_t sig[AXIS_DSA_SIG]; } Bundle;
static Bundle b, next;
static int current;
static int64_t version(const char *s) { return atoll(s); }
static void local_record(const char *s, const void *p, size_t n) { abort(); }
static void apply_update(int valid) { abort(); }
static void relay_tick(void) { abort(); }
#include "roster.h"
#include "grant.h"
static void capture(const void *, size_t, struct sockaddr_in *);
#define sendto(fd, p, n, flags, dest, size) capture(p, n, (struct sockaddr_in *)(dest))
#include "sync.h"

uint8_t psk[SLOTS][32];
Peer members[SLOTS];
Options options;
static int witnessed;
void connect_witness(const uint8_t *address) { assert(address && address[0] == 192); witnessed++; }
#define directory members
static Addr live[SLOTS];
static int sent, last, suggested, mapped_hints;
static Sync forwarded;
static int previous_pair, rechecked;
int private_history_stub(int i) { return i == 1 && previous_pair; }
void recheck_stub(int i, const uint8_t ip[4]) {
    assert(i == 1 && !memcmp(ip,(uint8_t[]){172,21,0,3},4));
    rechecked++;
}
_Noreturn void net_fail(const char *s) { fprintf(stderr, "%s\n", s); abort(); }
void member_notice(int i, size_t n) {}
double latency(int i) { return live[i].sa.sa_family ? 1 : -1; }
int connect_alternate_ready(int i) { return 0; }
int observed(int i, int f, Addr *a) {
    *a = live[i];
    return !f && latency(i) > 0;
}
void suggest(int i, int f, const uint8_t *data, int mapped) { suggested++; mapped_hints += mapped; }
static void capture(const void *p, size_t n, struct sockaddr_in *dest) {
    const Sync *s = p;
    last = member_index(&b.p, inet_ntoa(dest->sin_addr));
    int peer = s->block[0]*256 + s->block[1];
    if (s->kind == 'P' || s->kind == 'M') {
        assert(n == HEADER+(s->kind=='P' ? sizeof(Contact) : 6));
        forwarded = *s;
        sent++;
        return;
    }
    if (s->kind == 'Q') { assert(n == HEADER && peer == current); sent++; return; }
    assert(s->kind == '4' && n == HEADER+6 && last > 0 && (peer != last || options.share));
    assert(!memcmp(s->data, ipbytes(&live[peer]), 4) && !memcmp(s->data+4, port(&live[peer]), 2));
    sent++;
}
int lab_interfaces(struct ifaddrs **list) {
    static struct sockaddr_in ip = {.sin_family=AF_INET}, mask = {.sin_family=AF_INET};
    static struct ifaddrs link = {.ifa_flags=IFF_UP, .ifa_addr=(void *)&ip, .ifa_netmask=(void *)&mask};
    ip.sin_addr.s_addr = inet_addr("172.20.0.1");
    mask.sin_addr.s_addr = inet_addr("255.255.255.0");
    *list = &link;
    return 0;
}
void lab_free(struct ifaddrs *list) {}

static void mapped_contact(void) {
    sync_reset();
    current = 0;
    options = (Options){0};
    uint8_t hint[6] = {172,20,0,3,0xca,0xfe};
    live[1].v4.sin_addr.s_addr = inet_addr("172.20.0.3");
    live[2].v4.sin_addr.s_addr = inet_addr("172.20.0.2");
    assert(peer_from_v4(hint,live[2].local));
    assert(!peer_from_v4(hint,live[2].v4.sin_addr)); // not a source here
    assert(!peer_from_v4((uint8_t[]){172,20,0,255},live[2].local));
    introduction(1,1,'M',hint,6);
    assert(!sync_state.mapping[1].until); // no consent
    options.share = 1;
    hint[3]++;
    introduction(1,1,'M',hint,6);
    assert(!sync_state.mapping[1].until); // different address from observation
    hint[3]--;
    introduction(1,1,'M',hint,6);
    assert(sync_state.mapping[1].until > now);
    sync_send(2,'4',version(b.p.version),1);
    assert(forwarded.kind == 'M' && !memcmp(forwarded.data,hint,6));
    options.share = 0;
    live[1].v4.sin_family = 0;
    introduction(2,1,'M',hint,6);
    assert(!mapped_hints); // an ordinary helper cannot pick a different port
    sync_state.offered[2] = now + NOTICE_MS;
    hint[2]++;
    introduction(2,1,'M',hint,6);
    assert(!mapped_hints); // outside the volunteer's LAN
    hint[2]--;
    introduction(2,1,'M',hint,6);
    assert(mapped_hints == 1);
    now += NOTICE_MS;
    introduction(2,1,'M',hint,6);
    assert(mapped_hints == 1); // offer expired
}

static void private_contact(void) {
    sync_reset();
    b.p.count = 3;
    for (int i=0; i<3; i++) {
        members[i].port = HUB_PORT;
        live[i].v4.sin_family = AF_INET;
        live[i].v4.sin_port = htons(HUB_PORT);
        live[i].local.s_addr = inet_addr("172.20.0.1");
        live[i].v4.sin_addr.s_addr = inet_addr("172.20.0.2");
    }
    strcpy(b.p.nodes[0].ip,"10.0.0.254");
    struct in_addr own = {.s_addr=inet_addr("172.21.0.3")};
    uint8_t *challenge = sync_state.contact[1].nonce;
    randombytes(challenge,sizeof sync_state.contact[1].nonce);
    memcpy(psk[0],psk[1],32);
    current = 1;
    contact_send(2,0,challenge,&own);
    Sync reply = forwarded;
    current = 2;
    sent = 0;
    sync_state.query[0].other = 1;
    sync_state.query[0].at = now;
    contact_receive(1,&reply);
    assert(!sent); // the helper must observe the same address
    live[1].v4.sin_addr = own;
    contact_receive(1,&reply);
    assert(sent == 1 && last == 0);
    current = 0;
    sync_state.asked[1] = now + PATH_LEASE_MS;
    sync_state.contact[1].via = 2;
    contact_receive(2,&forwarded);
    assert(!rechecked); // a roster alone is insufficient
    previous_pair = 1;
    challenge[0] ^= 1;
    contact_receive(2,&forwarded);
    challenge[0] ^= 1;
    sync_state.asked[1] = now;
    contact_receive(2,&forwarded);
    sync_state.asked[1] = now + PATH_LEASE_MS;
    assert(!rechecked);
    contact_receive(2,&forwarded);
    contact_receive(2,&forwarded);
    assert(rechecked == 1); // exactly one new path check, never a live path
}

int main(void) {
    now = PATH_LEASE_MS;
    peers = directory;
    npeers = b.p.count = SLOTS;
    strcpy(b.p.version, "1");
    for (int i = 1; i < SLOTS; i++) {
        snprintf(b.p.nodes[i].ip, 16, "10.0.0.%d", i);
        randombytes(psk[i], sizeof psk[i]);
        live[i].v4.sin_family = AF_INET;
        live[i].v4.sin_addr.s_addr = htonl(0xc0000200u+i);
        *port(&live[i]) = htons(HUB_PORT);
        member_moved(i, 0);
        member_moved(i, 0);
    }
    // One pair per notice; changes are coalesced and observations rechecked.
    live[1].v4.sin_addr.s_addr = inet_addr("192.0.2.201");
    for (int i = 1; i < SLOTS; i++, now += NOTICE_MS) {
        announce_change();
        assert(sent == 2*i);
    }
    sent = 0;
    introduction(3, 1, 'Q', NULL, 0);
    member_moved(1, 0);
    announce_change();
    assert(sent == 2);
    now += NOTICE_MS;
    announce_change();
    assert(sent == 4 && last == 3); // recent requester beats roster neighbor 2
    member_moved(1, 0);
    sync_reset();
    announce_change();
    assert(sent == 4);

    b.p.count = npeers = 3;
    for (int i = 1; i <= 2; i++) {
        live[i].local.s_addr = inet_addr("172.20.0.1");
        live[i].v4.sin_addr.s_addr = htonl(0xac140001u+i);
    }
    member_moved(1, 0);
    announce_change();
    assert(sent == 6);
    live[2].v4.sin_addr.s_addr = inet_addr("172.21.0.3");
    member_moved(1, 0);
    announce_change();
    assert(sent == 6);
    uint8_t hint[6];
    memcpy(hint, ipbytes(&live[1]), 4);
    memcpy(hint+4, port(&live[1]), 2);
    introduction(2, 1, '4', hint, 6);
    assert(!suggested);
    memcpy(directory[1].v4[0], hint, 4);
    directory[1].port = HUB_PORT;
    hint[5] ^= 1;
    introduction(2, 1, '4', hint, 6);
    assert(!suggested);
    hint[5] ^= 1;
    introduction(2, 1, '4', hint, 6);
    introduction(2, 1, '4', hint, 6);
    assert(suggested == 1);
    live[2].v4.sin_addr.s_addr = inet_addr("172.20.0.3");
    member_moved(1, 0);
    announce_change();
    assert(sent == 6); // Do not echo the introduction back to its source.
    now += NOTICE_MS;
    memset(directory, 0, sizeof directory);
    connect_remember(1, 0, &live[1]);
    introduction(2, 1, '4', hint, 6);
    assert(suggested == 2);
    now += NOTICE_MS;
    hint[3] = 17;
    directory[1].port = HUB_PORT;
    introduction(2, 1, '4', hint, 6);
    assert(suggested == 3); // new address on the proven helper's LAN
    now += NOTICE_MS;
    hint[2] = 1;
    introduction(2, 1, '4', hint, 6);
    assert(suggested == 3); // arbitrary off-link address
    // A self-observation requires a volunteer, live public tuples and
    // a matching, unexpired request. No router or network traffic here.
    request_observation(2);
    assert(!sync_state.observe_until);
    options.mapping = "auto";
    request_observation(2);
    assert(!sync_state.observe_until);
    live[2].v4.sin_addr.s_addr = inet_addr("192.0.2.2");
    request_observation(2);
    assert(sync_state.observe_until > now);
    introduction(2, current, '4', hint, 6);
    assert(!witnessed);
    memcpy(hint,ipbytes(&live[2]),4);
    introduction(1, current, '4', hint, 6);
    assert(!witnessed);
    introduction(2, current, '4', hint, 6);
    introduction(2, current, '4', hint, 6);
    assert(witnessed == 1);
    now += NOTICE_MS;
    request_observation(2);
    now += NOTICE_MS;
    introduction(2, current, '4', hint, 6);
    assert(witnessed == 1);
    sent = 0;
    introduction(2,2,'Q',NULL,0);
    assert(!sent);
    options.share = 1;
    introduction(2,2,'Q',NULL,0);
    introduction(2,2,'Q',NULL,0);
    assert(sent == 1);
    private_contact();
    mapped_contact();
    puts("Introductions: bounded changes, priority, roster reset, LAN scope and paired contact passed");
}
