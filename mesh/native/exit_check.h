// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// One selected exit, owned by the existing Mesh poll loop. Check only
// after demand. Never use an outer discovery socket to validate an exit.
#include "transport.h"
enum { INTERNET_UNKNOWN, INTERNET_CHECKING, INTERNET_ONLINE, INTERNET_OFFLINE };
static inline const char *internet_label(int state) {
    switch (state) {
        case INTERNET_CHECKING: return "checking";
        case INTERNET_ONLINE: return "online";
        case INTERNET_OFFLINE: return "offline";
        default: return "unknown";
    }
}
typedef struct {
    int state, demand, round, count;
    int64_t start, next, observed;
    // Every known observer, at least two, and two rounds before warning. A gateway may send
    // some destinations through a proxy that drops them while others work.
    Addr targets[OBSERVERS];
    uint8_t query[OBSERVERS][20];
} ExitCheck;
static inline void exit_success(ExitCheck *c, int64_t t) {
    c->state = INTERNET_ONLINE;
    c->observed = t;
    c->next = t + PATH_LEASE_MS;
    c->round = c->demand = 0;
}
static inline int exit_response(ExitCheck *c, int64_t t, Addr *from, const uint8_t *b, size_t n) {
    if (!c->round || n < 20 || n % 4 || b[0] != 1 || b[1] != 1 ||
        (size_t)(b[2]*256 + b[3]) != n - 20) return 0;
    for (int j = 0; j < c->count; j++) {
        if (equal(from, &c->targets[j]) && !memcmp(b+4, c->query[j]+4, 16)) {
            exit_success(c, t);
            return 1;
        }
    }
    return 0;
}
static inline void exit_check(ExitCheck *c, int64_t t, int64_t heard,
                              int (*send_check)(Addr *, const uint8_t *, size_t)) {
    if (!heard || t - heard >= PATH_LEASE_MS) {
        *c = (ExitCheck){0};
        return;
    }
    if (t < c->next) return;
    if (!c->round) {
        if (c->state == INTERNET_ONLINE && t - c->observed >= PATH_LEASE_MS)
            c->state = INTERNET_UNKNOWN;
        if (!c->demand) return;
        c->demand = 0;
        c->count = exit_observers(c->targets, OBSERVERS);
        if (c->count < 2) {
            c->next = t + NOTICE_MS;
            return;
        }
        c->start = t;
        if (c->state != INTERNET_OFFLINE) c->state = INTERNET_CHECKING;
    } else if (c->round == 2) {
        // Do not turn loss of the tunnel, or a sleeping device, into a
        // diagnosis of the gateway's internet connection.
        c->state = heard > c->start && t - c->start < PATH_LEASE_MS
            ? INTERNET_OFFLINE : INTERNET_UNKNOWN;
        if (c->state == INTERNET_OFFLINE) c->observed = t;
        c->next = t + NOTICE_MS;
        c->round = c->demand = 0;
        return;
    }
    for (int j = 0; j < c->count; j++) {
        uint8_t *q = c->query[j];
        if (!c->round) {
            memcpy(q, (uint8_t[]){0,1,0,0,0x21,0x12,0xa4,0x42}, 8);
            randombytes(q+8, 12);
        }
        if (!send_check(&c->targets[j], q, sizeof c->query[j])) {
            *c = (ExitCheck){.next=t+NOTICE_MS};
            return;
        }
    }
    c->round++;
    c->next = t + NOTICE_MS;
}
