// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#include <time.h>
// Only a member that accepted the signed reservation live may redeem it.
// A restored directory without its local permit cannot recreate that permit.
typedef struct { uint8_t serial[32]; Hints hints; uint8_t mapped[6], proof[32]; } Ready;
static Ready notice;
static int candidate = -1;
static int64_t offer_until;
static int pledged(const Policy *p) {
    return !p->delegation.claimed && designated(p) >= 0 &&
           valid_until(p->delegation.grant.until) > (uint64_t)time(NULL);
}
static void stop_worker(void) { worker_running(-1); }
static int redemption_notice(void) {
    if (candidate >= 0 && now >= offer_until) { candidate = -1; unlink("redeemer"); }
    if (!options.redeem) return 0;
    if (!pledged(&b.p) || designated(&b.p) != current || access("permit", F_OK)) return 0;
    uint8_t permit[32];
    read_exact("permit", permit, 32, 1);
    if (memcmp(permit, b.p.delegation.grant.serial, 32)) return 0;
    if (!worker_running(0)) {
        unlink("ready");
        if (!worker_running(1)) return 0;
    }
    if (access("ready", F_OK)) return 0;
    read_exact("ready", &notice, sizeof notice, 1);
    return !memcmp(notice.serial, permit, 32);
}
static void redemption_reset(void) {
    candidate = -1;
    unlink("redeemer");
    unlink("confirmed");
    unlink("ready");
    if (!next.p.delegation.claimed ||
        memcmp(next.p.delegation.grant.serial, b.p.delegation.grant.serial, 32)) stop_worker();
}
static void note_offer(int i) {
    if (candidate < 0 || candidate == i) {
        if (candidate != i) local_record("redeemer", b.p.nodes[i].admission, 32);
        candidate = i;
        offer_until = now + 3 * NOTICE_MS;
    }
}
