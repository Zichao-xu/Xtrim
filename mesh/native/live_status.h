// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#if !defined(AXIS_PACKET_FLOW) && !defined(_WIN32)
#include <sys/file.h>
#include "exit_check.h"
#include "record.h"

// A short-lived view for "mesh peers --json", also used by Mac state.
// The signed roster stays immutable. The publisher holds an exclusive
// lock for its lifetime. A stopped or crashed publisher has no live view.
typedef struct {
    uint8_t network[32], path[SLOTS], internet;
    char revision[21], selected[65];
    int8_t local_network;
} LiveStatus;
static const char live_file[] = "live-status";

static inline int read_live(LiveStatus *s, const uint8_t *id, const Policy *p) {
    int fd = record_input(live_file, 1, 0);
    if (fd < 0) return 0;
    ssize_t n = read(fd, s, sizeof *s);
    if (n == (ssize_t)sizeof *s - 1) s->local_network = -1; // older writer
    int ok = (n == sizeof *s || n == (ssize_t)sizeof *s - 1) &&
        flock(fd, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK &&
        !memcmp(s->network, id, 32) && !memcmp(s->revision, p->version, sizeof s->revision) &&
        !s->selected[64];
    close(fd);
    return ok;
}
#endif
