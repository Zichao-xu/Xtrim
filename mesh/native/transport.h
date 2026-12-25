#pragma once
#include "wan.h"

#include <axis/device.h>

enum {
    FRAME = 4096,
    WINDOW = 4, // empirical: limit outstanding roster blocks during live traffic
    NOTICE_MS = 2000, // managed roster heartbeat and member seed retry cadence
    QUEUE = 256 * 1024,
    CONNECTIONS = 2 * LIMIT,
    CHANNELS = 2 * FAMILIES + SLOTS + CONNECTIONS + 2
};
#ifdef _WIN32
#include "win_socket.h"
#define socket_connecting socket_again
#else
#include <poll.h>
#include <netinet/tcp.h>
#include <net/if.h>
#define socket_close close
#define socket_again() (errno == EAGAIN || errno == EINTR)
#define socket_connecting() (errno == EINPROGRESS)
#define channel_pair(fds, worker) socketpair(AF_UNIX, SOCK_DGRAM, 0, fds)
#endif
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
typedef struct {
    uint8_t key[32];
} Member;
extern Member members[SLOTS];
extern int inner_seed;
extern int local_id, upstream, slots;
int nonblock(int);
int member_udp(int);
Stream *online(int);
void available(int, const uint8_t *);
void advertise(int, int, const uint8_t *);
void deliver(int, const uint8_t *, size_t);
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
void filter_init(void);
void filter_tag(uint8_t *out, int peer, const uint8_t *token, int source);
void hub_frame(Stream *, uint8_t *, size_t);
void hub_udp(int, Addr *, uint8_t *, size_t);
int roster_poll(void);
void roster_receive(void);
const char *member_name(int i);
int retained(const Policy *, int, const Policy *);
void volunteer(int);
void reset_controls(void);
void remap_links(const Policy *, const Policy *, int);
void node_init(void);
void node_frame(Stream *, uint8_t *, size_t);
void node_udp(int, Addr *, uint8_t *, size_t);
void node_tick(void);
int observed_peer(int, int, Addr *);
void node_close(void);
int tunnel_fd(int);
void outgoing(int);
int send_udp(int, Addr *, const void *, size_t);
void stun_reset(void);
void stun_tick(void);
int stun_receive(Addr *, const uint8_t *, size_t);
void mapping_tick(void);
void mapping_close(void);
void mapping_refresh(void);
void candidate_start(int, const uint8_t *);
void candidate_receive(int, uint8_t *, size_t);
void candidate_tick(int, int);
int candidate_send(int, uint8_t *, size_t);
void candidate_close(void);
void offer(int, const void *, size_t);
void ice_init(void);
void ice_start(int);
void ice_close(int);
void ice_tick(int, int);
int ice_send(int, const uint8_t *, size_t);
void ice_receive(int, const uint8_t *, size_t);
// Invitation-only observations use the bound admission socket.
int invite_mapping(int fd, uint8_t endpoint[6]);
void refresh_mapping(int fd);
int public_ipv4(Addr *a);

enum { PATH_LEASE_MS = 15000 }; // one path lease
typedef struct { uint8_t mapped[6], v6[16], stamp[8]; } HintMessage;
void discovery_init(int wait);
void signal_start(const uint8_t secret[32], int role, int64_t end, uint64_t ticket_expiry);
void signal_stop(void);
int signal_tick(const HintMessage *local, HintMessage *remote);
int signal_active(void);
void signal_paths(void);
void signal_retry(void);
void lan_seek(int fd, const uint8_t *b, size_t n);
