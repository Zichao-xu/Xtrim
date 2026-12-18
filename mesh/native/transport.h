#pragma once
#include "wan.h"
#include <poll.h>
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
    struct {
        UdpReport report;
        uint8_t token[32], arrived, previous;
        int issued;
    } check;
    size_t used, queued, offset;
    uint8_t input[FRAME + AXIS_OVERHEAD + 2], output[QUEUE];
} Stream;
typedef struct {
    uint8_t key[32];
} Member;
extern Member members[SLOTS];
extern int local_id, relay, upstream, slots;
int nonblock(int);
Stream *online(int);
void available(int, const uint8_t *);
void advertise(int, int, const uint8_t *, int);
void deliver(int, const uint8_t *, size_t);
const char *bridge_endpoint(int, const char *);
extern const Policy *network;
extern const SigningKey *identity_key;
extern const uint8_t *digest;
extern Stream *streams;
extern int udp[2];
extern int64_t now;
extern uint8_t instance[16];
int lookup(const uint8_t *key);
void queue(Stream *s, uint8_t kind, const void *data, size_t n);
int equal(Addr *a, Addr *b);
int same_ip(Addr *a, Addr *b);
void filter_init(Addr primary);
void filter_tag(uint8_t *out, int peer, const uint8_t *token, int source);
void hub_frame(Stream *, uint8_t *, size_t);
void hub_udp(int, Addr *, uint8_t *, size_t);
void node_init(void);
void node_frame(Stream *, uint8_t *, size_t);
void node_udp(int, Addr *, uint8_t *, size_t);
void node_tick(void);
int tunnel_fd(int);
void outgoing(int);
void send_udp(int, Addr *, const void *, size_t);
void stun_tick(void);
int stun_receive(Addr *, const uint8_t *, size_t);
