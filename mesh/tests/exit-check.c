// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Exercise the same state machine as PacketFlow and the Mac service.
#undef NDEBUG
#include <assert.h>
#include "exit_check.h"

static int available = 2, calls, send_ok = 1;
int exit_observers(Addr *out, int cap) {
    assert(cap == 2);
    for (int i = 0; i < available; i++) {
        out[i].v4.sin_family = AF_INET;
        out[i].v4.sin_port = htons(3478);
        out[i].v4.sin_addr.s_addr = htonl(0xac180001 + i);
    }
    return available;
}
static int send_check(Addr *a, const uint8_t *q, size_t n) {
    assert(ntohs(a->v4.sin_port) == 3478 && n == 20 && q[1] == 1);
    calls++;
    return send_ok;
}
_Noreturn void net_fail(const char *s) { fprintf(stderr, "%s\n", s); abort(); }
int main(void) {
    ExitCheck c = {0};
    int64_t t = PATH_LEASE_MS;
    exit_check(&c, t, t, send_check);
    assert(!calls && c.state == INTERNET_UNKNOWN);
    c.demand = 1;
    available = 1;
    exit_check(&c, t, t, send_check);
    assert(!calls && c.state == INTERNET_UNKNOWN);
    available = 2;
    c.demand = 1;
    t += NOTICE_MS;
    exit_check(&c, t, t, send_check);
    assert(calls == 2 && c.state == INTERNET_CHECKING);
    uint8_t reply[20];
    memcpy(reply, c.query[0], sizeof reply);
    reply[0] = 1;
    assert(!exit_response(&c, t, &c.targets[1], reply, sizeof reply));
    assert(!exit_response(&c, t, &c.targets[0], reply, sizeof reply - 1));
    t += NOTICE_MS;
    exit_check(&c, t, t, send_check);
    assert(calls == 4 && c.state == INTERNET_CHECKING);
    t += NOTICE_MS;
    exit_check(&c, t, t, send_check);
    assert(c.state == INTERNET_OFFLINE);
    t += PATH_LEASE_MS;
    exit_check(&c, t, t, send_check);
    assert(calls == 4); // waiting for the next real request
    c.demand = 1;
    exit_check(&c, t, t, send_check);
    assert(calls == 6 && c.state == INTERNET_OFFLINE);
    assert(!exit_response(&c, t, &c.targets[0], reply, sizeof reply));
    memcpy(reply+4, c.query[0]+4, 16);
    assert(exit_response(&c, t, &c.targets[0], reply, sizeof reply));
    assert(c.state == INTERNET_ONLINE);
    t += PATH_LEASE_MS;
    exit_check(&c, t, t, send_check);
    assert(c.state == INTERNET_UNKNOWN && calls == 6);
    c.demand = 1;
    exit_check(&c, t, t, send_check);
    exit_check(&c, t + NOTICE_MS, 0, send_check);
    assert(!c.round && c.state == INTERNET_UNKNOWN);
    c.demand = 1;
    send_ok = 0;
    exit_check(&c, t, t, send_check);
    assert(c.state == INTERNET_UNKNOWN && !c.round);
    c.demand = 1;
    send_ok = 1;
    t += NOTICE_MS;
    exit_check(&c, t, t, send_check);
    exit_success(&c, t+1);
    assert(c.state == INTERNET_ONLINE && !c.round);
    puts("Exit demand, retries, response matching, recovery, idle and missing path passed");
}
