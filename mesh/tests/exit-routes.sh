#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Exercise the real exit route generator without touching the host route table.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
{
    cat <<'C'
#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef __APPLE__
#undef __APPLE__
#endif
#ifdef TEST_DARWIN
#define __APPLE__ 1
static uint64_t next = 1ULL << 24; // exclude this-network (0/8)
#else
static uint64_t next;
#endif
static void add_route(const char *prefix) {
    char ip[16], extra;
    unsigned bits;
    struct in_addr address;
    if (sscanf(prefix, "%15[0-9.]/%u%c", ip, &bits, &extra) != 2 ||
        !bits || bits > 32 || inet_pton(AF_INET, ip, &address) != 1)
        exit(1);
    uint64_t size = 1ULL << (32 - bits);
    if (ntohl(address.s_addr) != next || next % size) exit(1);
    next += size;
}
int main(void) {
C
    sed -n '/^        exit_dns(ip, device);$/,/^        printf("Routing IPv4/{ /exit_dns(ip, device);/d; /printf("Routing IPv4/d; p; }' ../native/lan.c
    echo 'return next != (1ULL << 32); }'
} > "$tmp/routes.c"
for mode in TEST_DARWIN TEST_OTHER; do
    cc -Wall -Wextra -Werror "-D$mode" "$tmp/routes.c" -o "$tmp/routes"
    "$tmp/routes"
done
