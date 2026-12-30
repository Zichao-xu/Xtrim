// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#define _GNU_SOURCE
#include "net.h"
#include <time.h>
#ifndef _WIN32
#include <ifaddrs.h>
#endif

int64_t millis(void) {
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}
void randombytes(void *b, size_t n) { CHECK(!axis_randombytes(b, n), "system entropy unavailable"); }
void hex(char *out, const uint8_t *in, size_t n) {
    const char h[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        *out++ = h[in[i] >> 4];
        *out++ = h[in[i] & 15];
    }
    *out = 0;
}
int nonblock(int fd) {
#ifdef _WIN32
    u_long one = 1;
    if (fd >= 0 && ioctlsocket(fd, FIONBIO, &one)) {
#else
    if (fd >= 0 && (fcntl(fd, F_SETFD, FD_CLOEXEC) || fcntl(fd, F_SETFL, O_NONBLOCK))) {
#endif
        socket_close(fd);
        return -1;
    }
    return fd;
}
int same_ip(Addr *a, Addr *b) {
    return a->sa.sa_family == b->sa.sa_family &&
           !memcmp(ipbytes(a), ipbytes(b), a->sa.sa_family == AF_INET6 ? 16 : 4);
}
int equal(Addr *a, Addr *b) { return same_ip(a, b) && *port(a) == *port(b); }
int valid_address(const Addr *a) {
    if (a->sa.sa_family == AF_INET) {
        uint32_t u = ntohl(a->v4.sin_addr.s_addr);
        return u && (u >> 24) != 127 && (u >> 16) != 0xa9fe && (u >> 28) < 14;
    }
    if (a->sa.sa_family != AF_INET6)
        return 0;
    const struct in6_addr *v = &a->v6.sin6_addr;
    return !IN6_IS_ADDR_UNSPECIFIED(v) && !IN6_IS_ADDR_LOOPBACK(v) && !IN6_IS_ADDR_MULTICAST(v) &&
           !IN6_IS_ADDR_LINKLOCAL(v) && !IN6_IS_ADDR_V4MAPPED(v);
}
// UDP connect selects a source without sending a packet. Use the same
// uplink protection as the outer socket when an exit owns the default.
static int route_source(Addr *a, int (*protect)(int, int)) {
    int f = a->sa.sa_family == AF_INET6;
    int fd = socket(family(f), SOCK_DGRAM, 0);
    if (fd < 0) return 0;
    socklen_t n = addrsize(f);
    *port(a) = htons(9);
    int ok = (!protect || protect(fd, f)) && !connect(fd, &a->sa, n) &&
             !getsockname(fd, &a->sa, &n) && valid_address(a);
    socket_close(fd);
    return ok;
}
// Documentation prefixes keep discovery independent of servers.
// A disconnected LAN may have only specific routes. Never guess between
// separate networks or publish a host-only tunnel address.
static void single_lan(int f, uint8_t *out) {
    struct ifaddrs *list;
    if (getifaddrs(&list)) return;
    int count = 0, bytes = f ? 16 : 4;
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != family(f) ||
            !(it->ifa_flags & IFF_UP) || (it->ifa_flags & IFF_LOOPBACK)) continue;
        Addr a = {0};
        memcpy(&a.sa,it->ifa_addr,addrsize(f));
        if (!valid_address(&a) || (f && !unique_local_v6(ipbytes(&a)))) continue;
        const uint8_t *mask = f ? ((struct sockaddr_in6 *)it->ifa_netmask)->sin6_addr.s6_addr
                                : (const uint8_t *)&((struct sockaddr_in *)it->ifa_netmask)->sin_addr;
        int j = 0;
        while (j < bytes && mask[j] == 255) j++;
        if (j == bytes) continue;
        memcpy(out, ipbytes(&a), bytes);
        count++;
    }
    freeifaddrs(list);
    if (count != 1) memset(out, 0, bytes);
}
void gather_hints(Hints *out) {
    memset(out, 0, sizeof *out);
    for (int f = 0; f < FAMILIES; f++) {
        Addr a = {0};
        a.sa.sa_family = family(f);
        inet_pton(family(f), f ? "2001:db8::1" : "192.0.2.1", ipbytes(&a));
        if (route_source(&a, NULL)) {
            if (!f) memcpy(out->v4, ipbytes(&a), 4);
            else if (!ipv4_only() && global_v6(ipbytes(&a))) memcpy(out->v6, ipbytes(&a), 16);
        }
    }
    if (!memcmp(out->v4, (uint8_t[4]){0}, 4)) single_lan(0,out->v4);
}
void member_hints(Hints *out) {
    gather_hints(out);
    if (ipv4_only() || out->v6[0]) return;
    // Preserve global precedence. Only a locally assigned unique-local
    // source is eligible as a private hint in the signed member card.
    Addr a = {.v6.sin6_family=AF_INET6};
    inet_pton(AF_INET6,"fd00::1",ipbytes(&a));
    if (route_source(&a,NULL) && unique_local_v6(ipbytes(&a)))
        memcpy(out->v6,ipbytes(&a),16);
    else single_lan(1,out->v6);
}
int member_v6(Addr *a) {
    if (a->sa.sa_family != AF_INET6) return 0;
    if (global_v6(ipbytes(a))) return 1;
    if (!unique_local_v6(ipbytes(a))) return 0;
    // A ULA from the previous LAN is not a public discovery target.
    if (a->link) return unique_local_v6(a->local6.s6_addr);
    Addr source = *a;
    return route_source(&source,NULL) && unique_local_v6(ipbytes(&source)) && !same_ip(&source,a);
}
int private_v4(uint32_t h) {
    return (h >> 24) == 10 || (h >> 20) == 0xac1 || (h >> 16) == 0xc0a8 || (h >> 22) == 0x191;
}
static int candidate_v4(const uint8_t raw[4], int routed, int (*protect)(int, int),
                        const struct in_addr *bound) {
    uint32_t ip;
    memcpy(&ip, raw, 4);
    uint32_t h = ntohl(ip);
    Addr source = {.v4.sin_family = AF_INET};
    source.v4.sin_addr.s_addr = ip;
    if (!valid_address(&source) || !raw[0]) return 0;
    if (!private_v4(h))
        return 1;
    // A default route alone is not proof. For an explicit private peer
    // allow a challenge from a private LAN, never from a tunnel /32.
    if (bound) source.v4.sin_addr = *bound;
    else if (routed && !route_source(&source, protect)) return 0;
    struct ifaddrs *list;
    if (getifaddrs(&list)) return 0;
    int match = 0;
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET) continue;
        uint32_t local = ((struct sockaddr_in *)it->ifa_addr)->sin_addr.s_addr;
        uint32_t mask = ((struct sockaddr_in *)it->ifa_netmask)->sin_addr.s_addr;
        if (local == ip) { match = 0; break; }
        if (!mask || mask == INADDR_BROADCAST || !(it->ifa_flags & IFF_UP) ||
            (it->ifa_flags & IFF_LOOPBACK)) continue;
        int on_link = !((local ^ ip) & mask);
        // /31 point-to-point networks have two usable ends.
        if (on_link && ntohl(~mask) > 1 && (!(ip & ~mask) || (ip & ~mask) == ~mask)) {
            match = 0;
            break;
        }
        if (routed && local != source.v4.sin_addr.s_addr) continue;
        if (on_link || (routed && private_v4(ntohl(local)))) match = 1;
    }
    freeifaddrs(list);
    return match;
}
int usable_v4(const uint8_t raw[4]) { return candidate_v4(raw, 0, NULL, NULL); }
int peer_v4(const uint8_t raw[4], int (*protect)(int, int)) {
    return candidate_v4(raw, 1, protect, NULL);
}
int peer_from_v4(const uint8_t raw[4], struct in_addr source) {
    return source.s_addr && candidate_v4(raw,1,NULL,&source);
}
// Introductions can refer to private endpoints only when both observations
// actually belong to one connected LAN. A default route is not evidence.
int same_lan_v4(const Addr *a, const Addr *b) {
    if (a->sa.sa_family != AF_INET || b->sa.sa_family != AF_INET ||
        !a->local.s_addr || a->local.s_addr != b->local.s_addr) return 0;
    uint32_t x = a->v4.sin_addr.s_addr, y = b->v4.sin_addr.s_addr;
    if (!private_v4(ntohl(x)) || !private_v4(ntohl(y))) return 0;
    struct ifaddrs *list;
    if (getifaddrs(&list)) return 0;
    int match = 0;
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET ||
            !(it->ifa_flags & IFF_UP) || (it->ifa_flags & IFF_LOOPBACK)) continue;
        uint32_t local = ((struct sockaddr_in *)it->ifa_addr)->sin_addr.s_addr;
        uint32_t mask = ((struct sockaddr_in *)it->ifa_netmask)->sin_addr.s_addr;
        if (local == a->local.s_addr && mask && mask != INADDR_BROADCAST &&
            !(((x ^ local) | (y ^ local)) & mask)) { match = 1; break; }
    }
    freeifaddrs(list);
    return match;
}
// Only additional global-scope IPv4 addresses fit for remote reachability.
void gather_alternates(const uint8_t known[4], uint8_t (*out)[4], unsigned cap) {
    struct ifaddrs *list;
    if (getifaddrs(&list)) return;
    unsigned count = 0;
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET ||
            !(it->ifa_flags & IFF_UP) || (it->ifa_flags & IFF_LOOPBACK)) continue;
        Addr a = {.v4 = *(struct sockaddr_in *)it->ifa_addr};
        if (!valid_address(&a) || private_v4(ntohl(a.v4.sin_addr.s_addr)) ||
            !memcmp(ipbytes(&a), known, 4)) continue;
        memcpy(out[count++], ipbytes(&a), 4);
        if (count == cap) break;
    }
    freeifaddrs(list);
}
int public_ipv4(Addr *a) {
    return a->sa.sa_family == AF_INET && valid_address(a) && ipbytes(a)[0] &&
           !private_v4(ntohl(a->v4.sin_addr.s_addr));
}
