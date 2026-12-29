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
    struct sockaddr_in addr, mask;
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
    GetAdaptersAddresses(AF_INET, 0, NULL, NULL, &size);
    IP_ADAPTER_ADDRESSES *a = malloc(size);
    if (!a || GetAdaptersAddresses(AF_INET, 0, NULL, a, &size)) { free(a); return -1; }
    for (IP_ADAPTER_ADDRESSES *p = a; p; p = p->Next) {
        if (p->OperStatus != IfOperStatusUp || p->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = p->FirstUnicastAddress; u; u = u->Next) {
            if (u->OnLinkPrefixLength > 32 || u->Address.lpSockaddr->sa_family != AF_INET) continue;
            struct ifaddrs *it = calloc(1, sizeof *it);
            if (!it) { free(a); freeifaddrs(*list); return -1; }
            it->ifa_next = *list;
            *list = it;
            it->ifa_flags = IFF_UP | IFF_RUNNING;
            it->index = p->IfIndex;
            it->ifa_addr = (struct sockaddr *)&it->addr;
            it->ifa_netmask = (struct sockaddr *)&it->mask;
            it->addr = *(struct sockaddr_in *)u->Address.lpSockaddr;
            ConvertLengthToIpv4Mask(u->OnLinkPrefixLength, &it->mask.sin_addr.s_addr);
            WideCharToMultiByte(CP_ACP, 0, p->FriendlyName, -1, it->ifa_name, sizeof it->ifa_name, NULL, NULL);
        }
    }
    free(a);
    return 0;
}
