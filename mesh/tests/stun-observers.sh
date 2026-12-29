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
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(ok, why) do { if (!(ok)) { puts(why); exit(1); } } while (0)
typedef union { struct sockaddr sa; struct sockaddr_in v4; struct sockaddr_in6 v6; } Addr;
static uint8_t *ipbytes(Addr *a) { return (uint8_t *)&a->v4.sin_addr; }
static int npeers = 6, self, sent, empty;
static int64_t now = 1;
static int equal(Addr *a, Addr *b) { return !memcmp(a, b, sizeof *a); }
static Addr address(int i) { Addr a = {0}; a.v4.sin_family = AF_INET; a.v4.sin_addr.s_addr = htonl(i); return a; }
static int observed_peer(int i, int f, Addr *a) { *a = address(100 + i); return !f; }
static void randombytes(uint8_t *b, size_t n) { memset(b, 7, n); }
static void tag(uint8_t *out, int peer, const uint8_t *b, size_t n) { memset(out, peer + (int)n + b[0], 32); }
static void send_udp(int f, Addr *a, const void *b, size_t n) { (void)f; (void)a; (void)n; sent++; empty += !((const uint8_t *)b)[1]; }
static void report(void) {}
C
    sed -n '/^typedef struct {$/,/^static int64_t next;/p; /^static int64_t next;/q' ../connect/stun.c
    sed -n '/^int valid_address(/,/^}/p; /^int private_v4(/,/^}/p; /^int public_ipv4(/,/^}/p' ../connect/net.c
    sed -n '/^static int preset_address(/,/^}/p; /^static int select_service(/,/^}/p' ../connect/stun.c
    sed -n '/^static void add_observer/,/^}/p' ../connect/stun.c
    echo 'static Addr discovery[4]; static int nservers;'
    sed -n '/^static void binding_request/,/^}/p; /^void stun_tick/,/^}/p; /^static void load_observers/,/^}/p' ../connect/stun.c
    cat <<'C'
int main(void) {
    Addr fake = address(0xc6120000), lan = address(0x0a000001), real = address(0xc0000201), selected = {0};
    struct addrinfo last = {.ai_addr = &real.sa};
    struct addrinfo middle = {.ai_addr = &lan.sa, .ai_next = &last};
    struct addrinfo first = {.ai_addr = &fake.sa, .ai_next = &middle};
    CHECK(select_service(&first, 1, &selected) && equal(&selected, &real), "skip fake and private answers for public discovery");
    CHECK(select_service(&first, 0, &selected) && equal(&selected, &fake), "preserve explicit address choice");
    CHECK(select_service(&middle, 0, &selected) && equal(&selected, &lan), "allow explicit LAN services");
    middle.ai_next = NULL;
    fake = address(0xc613ffff);
    CHECK(!select_service(&first, 1, &selected), "no usable public answer");
    fake = address(0xc6140000);
    CHECK(select_service(&first, 1, &selected) && equal(&selected, &fake), "outside the proxy range");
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
