// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "mesh.h"
#include "packet_size.h"
#include <axis/device.h>

enum {
    FRAME = 4096,
    QUEUE = 256 * 1024,
    CONNECTIONS = 2 * LIMIT,
    CHANNELS = 2 * FAMILIES + SLOTS + CONNECTIONS + 2
};
#define DOMAIN "axis-mesh-wan-v4"
typedef struct {
    uint8_t token[32], proof[32];
    int issued, observed, confirmed;
    uint8_t tested;
    Addr address;
} Observation;
// IPv4 observation on the existing encrypted Mesh control stream.
// All address fields are network-order bytes. No platform padding.
enum { UDP_INITIAL, UDP_UNSEEN, UDP_SEEN, UDP_CONFIRMED };
typedef struct {
    uint8_t status, external[4], tested, other_port[2], other_ip[4];
} UdpReport;
_Static_assert(sizeof(UdpReport) == 12, "UDP observation layout");
typedef struct Stream {
    int fd, f, active, fail, inbound;
    axis_device dev;
    axis_dpeer *remote;
    int64_t deadline, issued, tick;
    uint64_t sent, received;
    Addr address;
    int peer;
    uint8_t challenge[32], binding[32], instance[16];
    Observation obs[2];
    Addr idle_addr;
    int64_t mapped_until, refresh_after;
    uint8_t mapped[6];
    uint8_t delayed[32];
    int64_t due;
    struct {
        UdpReport report;
        uint8_t token[32], arrived, previous;
        int issued;
    } check;
    size_t used, queued, offset;
    uint8_t input[FRAME + AXIS_OVERHEAD + 2], output[QUEUE];
} Stream;
extern Peer members[SLOTS]; // the directory as Connect sees it
extern int inner_seed;
extern int local_id, upstream, slots;
Stream *online(int);
void deliver(int, const uint8_t *, size_t);
extern const Policy *network;
extern const SigningKey *identity_key;
extern const uint8_t *digest;
extern Stream *streams;
extern uint8_t instance[16];
int lookup(const uint8_t *key);
void queue(Stream *s, uint8_t kind, const void *data, size_t n);
void filter_init(void);
#ifndef AXIS_PACKET_FLOW
void filter_rebind(void);
#endif
void hub_frame(Stream *, uint8_t *, size_t);
void hub_udp(int, Addr *, uint8_t *, size_t);
int roster_poll(void);
void roster_receive(void);
typedef char Hostname[sizeof(((MemberInfo *)0)->name)];
static inline int valid_host(const uint8_t *s, size_t n) {
    if (!n || n >= sizeof(Hostname)) return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) return 0;
    }
    return 1;
}
const char *member_name(int i);
enum { PATH_UNKNOWN, PATH_DIRECT, PATH_RELAY, PATH_RECOVERING };
static inline const char *path_label(int kind) {
    switch (kind) {
        case PATH_DIRECT: return "direct";
        case PATH_RELAY: return "relay";
        case PATH_RECOVERING: return "recovering";
        default: return "unknown";
    }
}
static inline const char *connection_label(int path, int local_network, int json) {
    if (path == PATH_DIRECT) return json ? "connected" : "Connected (direct)";
    if (path == PATH_RELAY) return json ? "connected" : "Connected (relay)";
    if (!local_network) return json ? "no-uplink" : "No local network";
    if (local_network > 0) return json ? "searching" : "Unreachable";
    return json ? "unknown" : "Unknown";
}
void member_heard(int i);
void member_moved(int i, int f);
void member_notice(int i, size_t bytes);
int member_path(int i);
int64_t member_seen(int i);
#ifndef AXIS_PACKET_FLOW
void exit_traffic(int i);
int tunnel_socket(const char *device, int kind);
#endif
int retained(const Policy *, int, const Policy *);
void volunteer(int);
void shared_volunteer(int helper, int other);
void paired_offer(int, const void *, size_t);
void paired_mapping(const uint8_t endpoint[6]);
void reset_controls(const Policy *next);
void remap_links(const Policy *, const Policy *, int);
void node_open(int self);
void node_init(void);
void node_frame(Stream *, uint8_t *, size_t);
void node_tick(void);
int repair_timeout(int delay);
void node_close(void);
int tunnel_fd(int);
void outgoing(int);
