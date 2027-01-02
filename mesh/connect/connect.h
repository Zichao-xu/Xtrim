// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#pragma once
// Connect finds and holds a path to each peer it is handed. It knows no directory, address plan
// or role. The program hands it keys and address hints, moves packets through it, and carries a
// packet or a signal another way when Connect has no path.
#include "net.h"
#include "axis_kif.h"

enum {
    SLOTS = AXIS_KIF_PEERS + 1, // a peer list, this device included
    ALTERNATES = 17,
    RETRY_MS = 350,        // path probes, and whatever keeps their pace
    PATH_CHECK_MS = 3 * RETRY_MS, // outstanding proof and one waiting application record
    OBSERVERS = 4,         // public address observers in use at once
    OFFERED = 2*OBSERVERS,           // addresses a member offered in this exchange and the one before
    WINDOW = 4,            // empirical: datagrams a peer may send the program between two polls
    NOTICE_MS = 2000,      // the program lets every peer hear from it this often
    PATH_LEASE_MS = 15000, // one path lease
};
// Both ends hand over their peers, this device included, in the same order.
typedef struct {
    uint8_t key[32], secret[32]; // its public key, and a secret only this pair holds
    char inner[16];              // its address inside the tunnel: names it, and is never a path
    uint16_t port;               // where it listens, in host order
    uint8_t v4[ALTERNATES][4], v6[16]; // where it may be reached; v4[0] is its main address
} Peer;
typedef struct {
    uint8_t context[48];  // the same on both ends, bound into every path proof
    uint8_t instance[16]; // random, new for every start
    uint16_t port;        // the outer UDP port, in host order
    const char *mapping, *gateway; // "auto", "pcp", "pmp" or "upnp" at this router, or NULL
    int lease;                     // seconds
    const char *ice, *turn;        // permitted CIDR; "IPv4 port user password"; or NULL
    int no_tcp_offer;              // do not signal a simultaneous-open candidate
    void (*receive)(int peer, const uint8_t *, size_t); // a packet arrived
    int (*other)(int f, Addr *from, uint8_t *, size_t); // 32 or 33 bytes Connect did not ask for; 1: taken
    void (*signal)(int peer, const void *, size_t);     // carry this to the peer's connect_signal; the
                                                        // relay fills the first 4 bytes with our IPv4
    void (*mapped)(const uint8_t endpoint[6]);          // the router maps this address to us
    void (*withdrawn)(int peer);                        // its mapped address stopped working
    int (*protect)(int fd, int f);                      // 0 if this socket may enter the tunnel
    enum { PRIVATE_TCP_OFF, PRIVATE_TCP_DIAL, PRIVATE_TCP_LISTEN } private_tcp;
    void (*verified)(int peer, int f, const Addr *endpoint); // changed after a fresh path proof
    int uplinks; // host permits an outer UDP path on more than one interface
    int receive_bytes; // host's maximum flight for an outer data socket
    const unsigned *primary_link; // externally pinned primary, if any
    int (*pin_link)(int fd, unsigned link); // protect an extra outer socket
    void (*paired_offer)(int peer, const void *, size_t); // authenticated tunnel only
    int (*paired_tag)(int peer, const void *, size_t, uint8_t out[32]); // active pair only
} ConnectHost;

extern int64_t now; // the poll loop's clock (millis), set by the program before each call
extern int udp[FAMILIES]; // poll these and call connect_read
void connect_open(const ConnectHost *, const Peer *, int count, int self);
// Replace the list. from[i] is peer i's former place, whose path it keeps, or -1.
void connect_peers(const Peer *, int count, int self, const int *from);
// Both called by the poll loop. A remembered address is a hint, never a live route.
void connect_remember(int peer, int f, const Addr *endpoint);
void connect_network_changed(void);
void connect_demand(int peer); // local traffic without a path; no payload is retained
void connect_tick(void);
void connect_read(int f);
int connect_watches(struct pollfd *out); // caller reserves ALTERNATES + SLOTS entries
void connect_ready(struct pollfd *in, int count);
int connect_local_network(void); // -1 unobserved, 0 no usable address, 1 available
void connect_close(void);

int connect_direct(int peer, const void *, size_t); // 1: sent, 0: no direct path, -1: dropped
// A verified, active UDP leg. The generation changes when its proof or interface changes.
uint64_t connect_quality(int peer, int *weak);
double connect_rtt(int peer); // measured UDP path in ms, or -1
int connect_alternate_ready(int peer); // a direct stream or verified host ICE path
static inline int connect_reachable(int i) {
    return connect_rtt(i) >= 0 || connect_alternate_ready(i);
}
enum { CONNECT_RELAY = 2 }; // successful send through TURN
int connect_send(int peer, uint8_t *, size_t);      // otherwise same as connect_direct
int observed_peer(int peer, int f, Addr *);         // its outer address, if verified and live

// What the program learns elsewhere.
void connect_relay(int peer, int up);                     // the peer that carries our signals
void connect_available(int peer, const uint8_t *instance); // it can be signalled
int connect_known(int peer);
void connect_exchange(int peer, const uint8_t key[32]);   // with this session key, offer candidates
void connect_signal(int peer, uint8_t *, size_t);
void connect_paired_offer(int peer, const uint8_t *, size_t);
void connect_suggest(int peer, int f, const uint8_t *endpoint, int mapped);
int connect_familiar_v4(int peer, const uint8_t endpoint[6]);
// Only for an end-to-end authenticated reply witnessed on the member tunnel.
int connect_private_history(int peer);
void connect_recheck_private(int peer, const uint8_t ip[4]);
void connect_witness(const uint8_t *external); // our IPv4 as confirmed from outside, or NULL
void connect_cadence(int ms);                  // the relay peer's NAT allows this keepalive
void mapping_refresh(void);

// Proofs under a peer's secret, and the shared outer socket.
void tag(uint8_t out[32], int peer, const uint8_t *, size_t);
int valid_tag(const uint8_t mac[32], int peer, const uint8_t *, size_t);
void filter_tag(uint8_t out[32], int peer, const uint8_t token[32], int source);
int send_udp(int f, Addr *, const void *, size_t);
int member_udp(int f); // a socket with room for a WINDOW from every peer
void receive_capacity(int fd, int bytes);
void receive_space(int fd); // the same room on a socket of the program's own

// Before there is a peer: find our outer address, and swap addresses with the holder of a secret.
void stun_add(const char *);
void discovery_init(int wait, int presets);
// The last real addresses of those services, for the program to keep. A network that answers for
// them with its own, or not at all, must not leave us without any. Export returns 0 if none changed.
typedef struct { uint8_t id[32], v4[4]; } ServiceAddress;
enum { SERVICE_NAMES = 8 };
int discovery_export(ServiceAddress out[SERVICE_NAMES]);
void discovery_import(const ServiceAddress *, int count);
int exit_observers(Addr *out, int cap); // distinct configured public observers, no new DNS
int exit_brokers(Addr *out, int cap); // TCP confirmation via already configured services
int invite_mapping(int fd, uint8_t endpoint[6]);
void refresh_mapping(int fd);
void stun_reset(void);
typedef struct { uint8_t mapped[6], v6[16], stamp[8]; } HintMessage;
void signal_start(const uint8_t secret[32], int role, int64_t end, uint64_t ticket_expiry);
void signal_stop(void);
int signal_tick(const HintMessage *local, HintMessage *remote);
int signal_active(void);
