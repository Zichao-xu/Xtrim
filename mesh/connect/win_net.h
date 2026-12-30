// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#pragma once
#include <iphlpapi.h>
#include <netioapi.h>
#define IFNAMSIZ (IF_MAX_STRING_SIZE + 1)
#define IFF_RUNNING 0x40 // the list below holds only working adapters
struct ifaddrs {
    struct ifaddrs *ifa_next;
    struct sockaddr *ifa_addr, *ifa_netmask;
    union { struct sockaddr_in addr; struct sockaddr_in6 addr6; };
    union { struct sockaddr_in mask; struct sockaddr_in6 mask6; };
    unsigned ifa_flags, index;
    char ifa_name[IFNAMSIZ];
};
static inline void freeifaddrs(struct ifaddrs *p) {
    while (p) {
        struct ifaddrs *next = p->ifa_next;
        free(p);
        p = next;
    }
}
static inline int getifaddrs(struct ifaddrs **list) {
    ULONG size = 0;
    *list = NULL;
    GetAdaptersAddresses(AF_UNSPEC, 0, NULL, NULL, &size);
    IP_ADAPTER_ADDRESSES *a = malloc(size);
    if (!a || GetAdaptersAddresses(AF_UNSPEC, 0, NULL, a, &size)) { free(a); return -1; }
    for (IP_ADAPTER_ADDRESSES *p = a; p; p = p->Next) {
        if (p->OperStatus != IfOperStatusUp || p->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = p->FirstUnicastAddress; u; u = u->Next) {
            if (!u->Address.lpSockaddr) continue;
            int family = u->Address.lpSockaddr->sa_family;
            if ((family != AF_INET && family != AF_INET6) ||
                u->OnLinkPrefixLength > (family == AF_INET6 ? 128 : 32)) continue;
            struct ifaddrs *it = calloc(1, sizeof *it);
            if (!it) { free(a); freeifaddrs(*list); return -1; }
            it->ifa_next = *list;
            *list = it;
            it->ifa_flags = IFF_UP | IFF_RUNNING;
            it->index = family == AF_INET6 ? p->Ipv6IfIndex : p->IfIndex;
            it->ifa_addr = (struct sockaddr *)&it->addr;
            it->ifa_netmask = (struct sockaddr *)&it->mask;
            if (family == AF_INET6) {
                it->addr6 = *(struct sockaddr_in6 *)u->Address.lpSockaddr;
                it->mask6.sin6_family = AF_INET6;
                for (unsigned bit=0; bit<u->OnLinkPrefixLength; bit++)
                    it->mask6.sin6_addr.s6_addr[bit/8] |= 0x80u >> (bit%8);
            } else {
                it->addr = *(struct sockaddr_in *)u->Address.lpSockaddr;
                it->mask.sin_family = AF_INET;
                ConvertLengthToIpv4Mask(u->OnLinkPrefixLength, &it->mask.sin_addr.s_addr);
            }
            WideCharToMultiByte(CP_ACP, 0, p->FriendlyName, -1, it->ifa_name, sizeof it->ifa_name, NULL, NULL);
        }
    }
    free(a);
    return 0;
}
