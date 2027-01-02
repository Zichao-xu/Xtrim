#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
# Public services that resolve after members took the observer places must not end the tunnel.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
{
    cat <<'C'
#include <arpa/inet.h>
#include <netdb.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(ok, why) do { if (!(ok)) { puts(why); exit(1); } } while (0)
typedef union { struct sockaddr sa; struct sockaddr_in v4; struct sockaddr_in6 v6; } Addr;
static uint8_t *ipbytes(Addr *a) { return (uint8_t *)&a->v4.sin_addr; }
enum { OBSERVERS = 4 }; // as in connect.h
static int npeers = 6, self, sent, empty;
static int64_t now = 1;
static int equal(Addr *a, Addr *b) { return !memcmp(a, b, sizeof *a); }
static Addr address(int i) { Addr a = {0}; a.v4.sin_family = AF_INET; a.v4.sin_addr.s_addr = htonl(i); return a; }
static int observed_peer(int i, int f, Addr *a) { *a = address(100 + i); return !f; }
static void randombytes(uint8_t *b, size_t n) { memset(b, 7, n); }
static void tag(uint8_t *out, int peer, const uint8_t *b, size_t n) { memset(out, peer + (int)n + b[0], 32); }
static void send_udp(int f, Addr *a, const void *b, size_t n) { (void)f; (void)a; (void)n; sent++; empty += !((const uint8_t *)b)[1]; }
static void report(void) {}
static uint16_t *port(Addr *a) { return &a->v4.sin_port; }
typedef struct { uint8_t v4[4], v6[16]; } Hints;
static uint8_t uplink[4];
static void gather_hints(Hints *out) { memset(out, 0, sizeof *out); memcpy(out->v4, uplink, 4); }
C
    sed -n '/^typedef struct {$/,/^static int64_t next;/p; /^static int64_t next;/q' ../connect/stun.c
    sed -n '/^int valid_address(/,/^}/p; /^int private_v4(/,/^}/p; /^int public_ipv4(/,/^}/p' ../connect/net.c
    sed -n '/^static int synthetic(/,/^}/p; /^static int preset_address(/p; /^static int select_service(/,/^}/p' ../connect/stun.c
    sed -n '/^static void add_observer/,/^}/p' ../connect/stun.c
    echo 'typedef struct { char host[256]; int port, broker, preset, asking, known, doubted; Addr addr; uint8_t real[4]; } Name; static int learned;'
    echo 'static pthread_mutex_t resolved = PTHREAD_MUTEX_INITIALIZER; static Addr answer;'
    echo 'static int lookup(const char *h, const char *s, const struct addrinfo *i, struct addrinfo **r) {
        static struct addrinfo one; (void)h; (void)s; (void)i; one.ai_addr = &answer.sa; *r = &one; return !answer.sa.sa_family; }'
    echo 'static void forget(struct addrinfo *r) { (void)r; }'
    echo '#define CONNECT_TEST_LOOKUP'
    sed -n '/^static int resolve(/,/^}/p; /^static void \*resolver(/,/^}/p' ../connect/stun.c | sed 's/!getaddrinfo(/!lookup(/;s/(getaddrinfo(/(lookup(/;s/freeaddrinfo(/forget(/'
    echo 'static Addr discovery[OBSERVERS], brokers[2]; static int nservers, nbrokers;'
    sed -n '/^static unsigned word(/p' ../connect/stun.c
    sed -n '/^static const uint8_t \*mapped_address(/,/^}/p; /^void stun_question(/,/^}/p; /^int stun_answer(/,/^}/p; /^static void binding_request/p; /^void stun_tick/,/^}/p; /^static void load_observers/,/^}/p' ../connect/stun.c
    sed -n '/^static int untranslated(/,/^}/p; /^static int private_exchange(/,/^}/p; /^static int consensus(/,/^}/p' ../connect/stun.c
    echo 'static struct { int mapping; } config, *host = &config;'
    echo 'static struct { uint8_t endpoint[6]; } current;'
    echo 'static uint8_t external[4]; static int64_t witness_until, expires;'
    sed -n '/^void mapping_hint(/,/^}/p' ../connect/mapping.c
    cat <<'C'
static void test_lease(void) {
    uint8_t observed[] = {192,0,2,7,0xa5,0xb5}, hint[6] = {0};
    memcpy(current.endpoint,observed,6);
    memcpy(external,observed,4);
    expires = witness_until = now+1;
    mapping_hint(hint);
    CHECK(!hint[0], "lease without local authorization");
    config.mapping = 1;
    external[3]++;
    mapping_hint(hint);
    CHECK(!hint[0], "lease and observation disagree");
    external[3]--;
    mapping_hint(hint);
    CHECK(!memcmp(hint,observed+4,2) && !memcmp(hint+2,observed,4), "lease hint encoding");
    hint[5]++;
    mapping_hint(hint);
    CHECK(hint[5] != observed[3], "another uplink must retain its own observation");
    memset(hint,0,6);
    expires = now;
    mapping_hint(hint);
    CHECK(!hint[0], "expired lease");
    expires++;
    witness_until = now;
    mapping_hint(hint);
    CHECK(!hint[0], "expired observation");
}
// Every observer reports the uplink's IP or another, on a port. 1 if that leaves one endpoint to publish.
static int agree(int fd, const uint32_t *ips, const int *ports, int n, uint8_t out[6]) {
    memset(observers, 0, sizeof observers);
    for (count = 0; count < n; count++) {
        uint8_t v[6] = {ports[count] >> 8, ports[count], ips[count] >> 24, ips[count] >> 16, ips[count] >> 8, ips[count]};
        observers[count].received = 1;
        binding_request(&observers[count]);
        for (int j = 0; j < 6; j++) observers[count].mapping[j] = v[j] ^ observers[count].request[j < 2 ? 4+j : 2+j];
    }
    return consensus(fd, out, 0);
}
static void test_answer(void) {
    uint8_t q[20], out[6], r[32] = {1,1,0,12}, want[6] = {8,8,1,1,0xa5,0xb5};
    stun_question(q);
    memcpy(r + 4, q + 4, 16);
    r[21] = 32, r[23] = 8, r[25] = 1;
    for (int j = 0; j < 2; j++) r[26+j] = want[4+j] ^ q[4+j];
    for (int j = 0; j < 4; j++) r[28+j] = want[j] ^ q[4+j];
    CHECK(stun_answer(q, r, sizeof r, out) && !memcmp(out, want, 6), "an answer names address, then port");
    r[19] ^= 1;
    CHECK(!stun_answer(q, r, sizeof r, out), "an answer to another question");
    r[19] ^= 1;
    CHECK(!stun_answer(q, r, sizeof r - 4, out), "a truncated answer");
}
static void test_consensus(void) {
    enum { OWN = 0x08080101, OTHER = 0x08080202 };
    Addr a = {.v4.sin_family = AF_INET};
    socklen_t len = sizeof a.v4;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(fd >= 0 && !bind(fd, &a.sa, len) && !getsockname(fd, &a.sa, &len), "no test socket");
    int bound = ntohs(*port(&a)), proxied = bound == 36177 ? 36178 : 36177;
    uint8_t out[6], want[6] = {bound >> 8, bound, 8, 8, 1, 1};
    uint32_t same[] = {OWN, OWN, OWN, OWN}, two[] = {OTHER, OWN};
    int mixed[] = {proxied, bound, proxied, bound}, moved[] = {proxied, proxied + 1};
    memset(uplink, 0, 4);
    CHECK(!agree(fd, same, mixed, 4, out), "behind a NAT, two ports prove no endpoint");
    memcpy(uplink, (uint8_t[]){8, 8, 1, 1}, 4);
    CHECK(agree(fd, same, mixed, 4, out) && !memcmp(out, want, 6), "a proxy on the gateway hides its own public address");
    CHECK(!agree(fd, same, moved, 2, out), "never publish a port nobody saw as ours");
    memset(uplink, 0, 4);
    CHECK(agree(fd, two, mixed, 2, out) && !memcmp(out, want, 6), "two exits keep the port-preserving one");
    // One service through a proxy, by its rules. The NAT keeps one endpoint for all others.
    uint32_t ruled[] = {OWN, OTHER, OWN, OWN}, halves[] = {OWN, OTHER, OWN, OTHER}, apart[] = {OWN, OTHER, OWN};
    int steady[] = {proxied, proxied + 1, proxied, proxied}, pairs[] = {proxied, proxied + 1, proxied, proxied + 1};
    int random[] = {proxied, proxied + 1, proxied + 2};
    uint8_t most[6] = {proxied >> 8, proxied, 8, 8, 1, 1};
    CHECK(agree(fd, ruled, steady, 4, out) && !memcmp(out, most, 6), "one proxied service must not hide the common endpoint");
    CHECK(!agree(fd, halves, pairs, 4, out), "an even split proves no endpoint");
    CHECK(!agree(fd, apart, random, 3, out), "a port per destination proves no endpoint");
    uint32_t local[] = {0xac140002};
    memcpy(uplink, (uint8_t[]){172,20,0,2}, 4);
    CHECK(!agree(fd, local, &bound, 1, out), "no private hint to default brokers");
    nbrokers = 1;
    brokers[0] = address(0xac140003);
    CHECK(!consensus(fd,out,0), "no private hint from an unknown observer");
    observers[0].server = address(0xac140001);
    CHECK(consensus(fd,out,0) && !memcmp(out+2,uplink,4), "private deployment on matching LAN");
    CHECK(!consensus(fd,out,1), "no private hint in a public ticket field");
    brokers[1] = address(0xc0000201);
    nbrokers = 2;
    CHECK(!consensus(fd,out,0), "no private hint to mixed broker set");
    nbrokers = 0;
    count = 0;
}
int main(void) {
    test_lease();
    test_answer();
    test_consensus();
    Addr fake = address(0xc6120000), lan = address(0x0a000001), real = address(0xc0000201), selected = {0};
    struct addrinfo last = {.ai_addr = &real.sa};
    struct addrinfo middle = {.ai_addr = &lan.sa, .ai_next = &last};
    struct addrinfo first = {.ai_addr = &fake.sa, .ai_next = &middle};
    CHECK(select_service(&first, 1, 0, &selected) && equal(&selected, &real), "skip fake and private answers for public discovery");
    CHECK(select_service(&first, 1, 1, &selected) && equal(&selected, &real), "a broker prefers its real address");
    CHECK(select_service(&first, 0, 0, &selected) && equal(&selected, &fake), "preserve explicit address choice");
    CHECK(select_service(&middle, 0, 0, &selected) && equal(&selected, &lan), "allow explicit LAN services");
    middle.ai_next = NULL;
    fake = address(0xc613ffff);
    CHECK(!select_service(&first, 1, 0, &selected), "no usable public answer");
    CHECK(select_service(&first, 1, 1, &selected) && equal(&selected, &fake), "a proxy may carry a broker");
    CHECK(!select_service(&middle, 1, 1, &selected), "no private answer for a preset broker");
    fake = address(0xc6140000);
    CHECK(select_service(&first, 1, 0, &selected) && equal(&selected, &fake), "outside the proxy range");
    Name name = {.broker = 1, .preset = 1, .port = 1883, .asking = 1};
    resolver(&name);
    CHECK(!name.known && !name.asking, "a failed lookup can be asked again");
    answer = address(0xc6120001);
    resolver(&name);
    CHECK(name.known && name.addr.v4.sin_addr.s_addr == answer.v4.sin_addr.s_addr, "a proxy's address serves until a real one is known");
    answer = address(0xc0000202);
    resolver(&name);
    Addr kept = name.addr;
    CHECK(kept.v4.sin_addr.s_addr == answer.v4.sin_addr.s_addr, "a real address replaces a proxy's");
    answer = address(0xc6120001);
    resolver(&name);
    CHECK(equal(&name.addr, &kept), "the exit's proxy must not replace a real address");
    name.doubted = 1;
    resolver(&name);
    CHECK(equal(&name.addr, &answer) || name.addr.v4.sin_addr.s_addr == answer.v4.sin_addr.s_addr, "a dead real address yields to the proxy's");
    CHECK(!memcmp(name.real, ipbytes(&kept), 4), "and stays remembered");
    name.addr = kept;
    answer = address(0);
    answer.sa.sa_family = 0;
    resolver(&name);
    CHECK(equal(&name.addr, &kept), "a failed lookup keeps the last address");
    stun_tick();
    CHECK(count == 4 && observers[3].peer, "members fill the free places");
    for (nservers = 0; nservers < 4; nservers++) discovery[nservers] = address(1 + nservers);
    load_observers();
    CHECK(count == 4 && configured == 4 && !observers[0].peer && !observers[3].peer, "services replace members");
    sent = 0;
    stun_tick();
    CHECK(sent == 4 && !empty, "a new round asks every service");
    count = configured = 0; // one address of the user's own, then four services
    add_observer(address(50));
    load_observers();
    CHECK(count == 4 && configured == 4, "services stop at the last place");
    puts("Late STUN services keep the tunnel");
}
C
} >"$tmp/test.c"
cc -Wall -Wextra -Werror -o "$tmp/test" "$tmp/test.c"
"$tmp/test"
