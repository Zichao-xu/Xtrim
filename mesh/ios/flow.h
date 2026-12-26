#pragma once
#include <stdint.h>
#include <stddef.h>

enum { FLOW_MTU = 1500 - 40 - 8 - 32 }; // IPv6 + UDP + AXIS overhead
enum { FLOW_BURST = 64 }; // Match the Mesh bridge.
// Another member as the platform sees it. active: 0 inactive, -1 authenticated, positive direct
// RTT in ms. exit: its node ID if it may be chosen. subnet: its signed network or NULL, local
// when this device is attached to an overlapping one and the platform must not route it.
typedef struct {
    const char *ip, *ip6, *name, *exit, *subnet;
    int active, local;
} FlowMember;
// One provider process owns one Mesh home and one blocking call.
typedef struct {
    int fd; // one IP datagram per read/write
    // dns: the exit's resolver, or NULL without an exit. exit6: that exit carries IPv6 too.
    int (*routes)(const char *local, const char *local6, const FlowMember *members, int count, const char *dns, int exit6);
    void (*status)(const char *local, const FlowMember *members, int count, uint64_t rx, uint64_t tx,
                   const char *selected, const char *version);
    const char *selected; // signed node ID, never a reusable address
} PacketFlow;
int flow_run(PacketFlow io, const char *home, const char *invitation);
void flow_stop(void);
