#pragma once
#include <stdint.h>
#include <stddef.h>

enum { FLOW_MTU = 1500 - 40 - 8 - 32 }; // IPv6 + UDP + AXIS overhead
enum { FLOW_BURST = 64 }; // Match the Mesh bridge.
// One provider process owns one Mesh home and one blocking call.
typedef struct {
    int fd; // one IPv4 datagram per read/write
    int (*routes)(const char *local, const char **hosts, int count, const char *dns);
    // Per member: 0 inactive, -1 authenticated, positive direct RTT in ms.
    void (*status)(const char *local, const char **hosts, const char **names,
                   const int *active, int count, uint64_t rx, uint64_t tx,
                   const char **exits, const char *selected, const char *version);
    const char *selected; // signed node ID, never a reusable address
} PacketFlow;
int flow_run(PacketFlow io, const char *home, const char *invitation);
void flow_stop(void);
