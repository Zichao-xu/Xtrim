#pragma once
#include "mesh.h"

enum { HUB_PORT = 42421, FAMILIES = 2 };
typedef union {
    struct sockaddr sa;
    struct sockaddr_in v4;
    struct sockaddr_in6 v6;
} Addr;
extern Addr hubs[FAMILIES];
int valid_address(const Addr *a);
extern uint8_t hub_public[32], hub_private[32];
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
void stun_add(const char *);
