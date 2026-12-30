// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Offline only: count dial attempts, never open a socket. Link lan.c for
// the real retained() check. Discard unrelated engine code at link time.
#undef NDEBUG
#include <assert.h>
#include "transport.h"
static int attempts, reachable;
#define socket(...) (++attempts, -1)
#define nonblock(fd) (fd)
#include "transport.c"

Options options;
int64_t now;
uint8_t psk[SLOTS][32];
double connect_rtt(int i) { return i == reachable ? 1 : -1; }
int connect_alternate_ready(int i) { return 0; }
void connect_relay(int i, int up) { assert(i == -1 && !up); }
void connect_witness(const uint8_t *address) { assert(!address); }
void axis_device_free(axis_device *d) { abort(); }
_Noreturn void net_fail(const char *s) { fprintf(stderr, "%s\n", s); abort(); }

int main(void) {
    static Policy initial, reordered, revoked;
    static Stream session;
    streams = &session;
    slots = 1;
    network = &initial;
    initial.count = 3;
    for (int i = 0; i < 3; i++) {
        snprintf(initial.nodes[i].key, 65, "member%d", i);
        snprintf(initial.nodes[i].ip, 16, "10.0.0.%d", i+1);
    }
    options.member = "10.0.0.2";
    inner_seed = 1;
    now = PATH_LEASE_MS;
    reachable = 1;
    connect_seed(inner_seed);
    assert(!attempts); // direct candidate, no installed pair yet
    psk[1][0] = psk[2][0] = 1;
    reachable = 2;
    connect_seed(inner_seed);
    volunteer(2);
    assert(!attempts && inner_seed == 1); // no path to selection, competing volunteer
    reachable = 1;
    connect_seed(inner_seed);
    assert(attempts == 1);

    reordered = initial;
    reordered.nodes[1] = initial.nodes[2];
    reordered.nodes[2] = initial.nodes[1];
    strcpy(reordered.nodes[2].ip, "10.0.0.4");
    strcpy(reordered.nodes[1].ip, options.member);
    reset_controls(&reordered);
    network = &reordered;
    assert(inner_seed == 2 && upstream == -1 && !retry_at);
    Addr selected = overlay(inner_seed);
    assert(selected.v4.sin_addr.s_addr == inet_addr("10.0.0.4"));
    revoked = reordered;
    revoked.nodes[2].admission[0]++;
    reset_controls(&revoked);
    network = &revoked;
    assert(inner_seed == -1);
    volunteer(1);
    connect_seed(inner_seed);
    assert(attempts == 1); // an address or key reused after revocation cannot inherit the choice
    options.member = NULL;
    volunteer(1);
    volunteer(1);
    assert(attempts == 2); // one attempt, then backoff
    inner_seed = 1;
    reset_controls(&initial);
    assert(inner_seed == -1); // a volunteer must offer again
    puts("Relay choice: cold start, explicit preference, reorder, revocation and fresh consent passed");
}
