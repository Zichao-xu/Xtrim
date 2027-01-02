// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#pragma once

// Shared by discovery and the installed client's transport description.
#define CONNECT_DEFAULT_BROKERS "test.mosquitto.org:1883,broker.emqx.io:1883"
#define CONNECT_TCP_STUN "stun.nextcloud.com:443" // asked only where UDP gets no answer
// Sockets, addresses and the small helpers that Connect and its program share.
#include <axis/auth.h>
#include <axis/aead.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <arpa/inet.h>
#ifdef _WIN32
#include <windows.h>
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

_Noreturn void net_fail(const char *why); // supplied by the program: report and end this run
#define CHECK(x, msg) do { if (!(x)) net_fail(msg); } while (0)

enum { FAMILIES = 2 };
typedef struct {
    union {
        struct sockaddr sa;
        struct sockaddr_in v4;
        struct sockaddr_in6 v6;
    };
    // Local destination of a received check. Never serialized.
    union { struct in_addr local; struct in6_addr local6; };
    unsigned link; // explicit outbound interface, zero for OS routing
    int auxiliary; // separately bound source port, even after a default-route change
} Addr;
typedef struct { uint8_t v4[4], v6[16]; } Hints;
static inline int family(int f) { return f ? AF_INET6 : AF_INET; }
static inline socklen_t addrsize(int f) {
    return f ? sizeof(struct sockaddr_in6) : sizeof(struct sockaddr_in);
}
static inline uint8_t *ipbytes(Addr *a) {
    return a->sa.sa_family == AF_INET6 ? (uint8_t *)&a->v6.sin6_addr : (uint8_t *)&a->v4.sin_addr;
}
static inline uint16_t *port(Addr *a) {
    return a->sa.sa_family == AF_INET6 ? &a->v6.sin6_port : &a->v4.sin_port;
}
// Diagnostic isolation for managed enrollment and direct paths only.
static inline int ipv4_only(void) {
    const char *mode = getenv("AXIS_MESH_IPV4_ONLY");
    return mode && !strcmp(mode, "1");
}
int64_t millis(void);
void randombytes(void *, size_t);
void hex(char *, const uint8_t *, size_t);
int nonblock(int);
int valid_address(const Addr *a);
int same_ip(Addr *a, Addr *b);
int equal(Addr *a, Addr *b);
int private_v4(uint32_t ip); // host order
static inline int global_v6(const uint8_t *ip) { return (ip[0] & 0xe0) == 0x20; }
static inline int unique_local_v6(const uint8_t *ip) { return (ip[0] & 0xfe) == 0xfc; }
int member_v6(Addr *a); // signed/cached hints only, with an eligible source
int public_ipv4(Addr *a);
int usable_v4(const uint8_t raw[4]); // unsolicited candidates: private must be on-link
// Explicit invitation, signed address or last proved path only.
int peer_v4(const uint8_t raw[4], int (*protect)(int fd, int family_index));
// Only for a signed or previously proved peer and an explicit packet source.
int peer_from_v4(const uint8_t raw[4], struct in_addr source);
int same_lan_v4(const Addr *, const Addr *);
void gather_hints(Hints *);          // this device's own addresses
void member_hints(Hints *);          // private IPv6 only in signed membership
void gather_alternates(const uint8_t known[4], uint8_t (*out)[4], unsigned cap);
