// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

enum { FLOW_MTU = 1500 - 40 - 8 - 32 }; // IPv6 + UDP + AXIS overhead
enum { FLOW_BURST = 64 }; // Match the Mesh bridge.
// Another member as the platform sees it. active: 0 inactive, -1 authenticated, positive direct
// RTT in ms. exit: its node ID if it may be chosen. subnet: its signed network or NULL, local
// when this device is attached to an overlapping one and the platform must not route it.
typedef struct {
    const char *ip, *name, *exit, *subnet;
    int active, local;
    const char *path, *internet; // verified transport and selected exit only
    const char *connection; // same member state as the control API
    const char *exit_metrics; // optional flat JSON object, valid during the status callback
} FlowMember;
static inline const char *flow_exit_metrics(const FlowMember *m, const char *selected) {
    return m->exit_metrics && selected && *selected && m->exit && !strcmp(m->exit, selected)
        ? m->exit_metrics : NULL;
}
// One provider process owns one Mesh home and one blocking call.
typedef struct {
    int fd; // one IPv4 datagram per read/write
    int (*routes)(const char *local, const FlowMember *members, int count, const char *dns);
    void (*status)(const char *local, const FlowMember *members, int count, uint64_t rx, uint64_t tx,
                   const char *selected, const char *version);
    const char *selected; // signed node ID, never a reusable address
    const uint8_t *founder; // 32-byte device key: start a network here if there is none
} PacketFlow;
int flow_run(PacketFlow io, const char *home, const char *invitation);
void flow_stop(void);
// Offer one invitation to the network in home while flow_run is connected to it. Blocks until a
// device joins (0), nobody came in time (1) or it failed (-1). offer gets the text once, and NULL
// whenever it is asked whether the offer still stands: 0 withdraws it. key is the founder's.
// Call it in the engine's second copy only: README.md.
typedef int (*FlowOffer)(const char *text);
int flow_invite(const char *home, const uint8_t key[32], int seconds, FlowOffer offer);
