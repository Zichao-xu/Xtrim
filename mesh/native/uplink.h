// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// The exit captures IPv4 using narrower routes. After installation a query
// for an arbitrary Internet address would therefore select our own tunnel.
// Observe the underlying default route, on the same loop as path discovery.
#pragma once
#if defined(AXIS_PACKET_FLOW) && defined(__APPLE__)
#include <notify.h>
#include <notify_keys.h>
static int config_token;
int watch_network(void) {
    int fd = -1;
    return notify_register_file_descriptor(kNotifySCNetworkChange, &fd, 0, &config_token)
           == NOTIFY_STATUS_OK ? fd : -1;
}
void network_event(int fd) {
    int tokens[WINDOW];
    if (read(fd,tokens,sizeof tokens) > 0) connect_network_changed();
}
void unwatch_network(int fd) {
    if (fd >= 0) notify_cancel(config_token); // closes its descriptor too
}
#else
#ifdef _WIN32
static HANDLE route_notice, address_notice;
static int wake[2] = {-1, -1};
static void CALLBACK route_changed(void *ctx, PMIB_IPFORWARD_ROW2 row, MIB_NOTIFICATION_TYPE type) {
    if (!row || !row->DestinationPrefix.PrefixLength) send(wake[1], "r", 1, 0);
}
static void CALLBACK address_changed(void *ctx, PMIB_UNICASTIPADDRESS_ROW row, MIB_NOTIFICATION_TYPE type) {
    send(wake[1], "a", 1, 0);
}
static unsigned default_link(void) {
    PMIB_IPFORWARD_TABLE2 table;
    if (GetIpForwardTable2(AF_INET, &table)) return 0;
    uint64_t best = UINT64_MAX;
    unsigned link = 0;
    for (ULONG i = 0; i < table->NumEntries; i++) {
        MIB_IPFORWARD_ROW2 *r = &table->Table[i];
        if (r->DestinationPrefix.PrefixLength || r->Loopback ||
            r->InterfaceIndex == strtoul(device, NULL, 10)) continue;
        MIB_IPINTERFACE_ROW iface = {.Family = AF_INET, .InterfaceIndex = r->InterfaceIndex};
        if (GetIpInterfaceEntry(&iface) || !iface.Connected) continue;
        uint64_t metric = (uint64_t)r->Metric + iface.Metric;
        if (metric < best) { best = metric; link = r->InterfaceIndex; }
    }
    FreeMibTable(table);
    return link;
}
int watch_network(void) {
    if (channel_pair(wake, 0)) return -1;
    if (NotifyRouteChange2(AF_UNSPEC, route_changed, NULL, FALSE, &route_notice)) route_notice = NULL;
    if (NotifyUnicastIpAddressChange(AF_UNSPEC, address_changed, NULL, FALSE, &address_notice)) address_notice = NULL;
    if (!route_notice && !address_notice) {
        socket_close(wake[0]);
        socket_close(wake[1]);
        wake[0] = wake[1] = -1;
    }
    return wake[0];
}
static int changed(const char *buf, int size) { return size > 0; }
#elif defined(__APPLE__)
#include <SystemConfiguration/SystemConfiguration.h>
#include <net/route.h>
static unsigned default_link(void) {
    CFPropertyListRef value = SCDynamicStoreCopyValue(NULL, CFSTR("State:/Network/Global/IPv4"));
    if (!value) return 0;
    CFStringRef primary = CFGetTypeID(value) == CFDictionaryGetTypeID()
        ? CFDictionaryGetValue(value, CFSTR("PrimaryInterface")) : NULL;
    char name[IFNAMSIZ];
    unsigned link = primary && CFGetTypeID(primary) == CFStringGetTypeID() &&
        CFStringGetCString(primary, name, sizeof name, kCFStringEncodingUTF8) && strcmp(name, device)
        ? if_nametoindex(name) : 0;
    CFRelease(value);
    return link;
}
int watch_network(void) { return nonblock(socket(PF_ROUTE, SOCK_RAW, 0)); }
static int changed(const char *buf, int size) {
    if (size < 4) return 0;
    const struct rt_msghdr *r = (const void *)buf;
    if (r->rtm_type == RTM_NEWADDR || r->rtm_type == RTM_DELADDR || r->rtm_type == RTM_IFINFO) return 1;
    if (r->rtm_type != RTM_ADD && r->rtm_type != RTM_DELETE && r->rtm_type != RTM_CHANGE) return 0;
    if ((size_t)size < sizeof *r + sizeof(struct sockaddr_in) ||
        !(r->rtm_addrs & RTA_DST) || (r->rtm_flags & (RTF_HOST | RTF_LLINFO))) return 0;
    const struct sockaddr_in *dst = (const void *)(r+1);
    if (dst->sin_family == AF_INET6 && (size_t)size >= sizeof *r + sizeof(struct sockaddr_in6))
        return IN6_IS_ADDR_UNSPECIFIED(&((const struct sockaddr_in6 *)dst)->sin6_addr);
    return dst->sin_family == AF_INET && !dst->sin_addr.s_addr;
}
#else
#include <net/route.h>
#ifndef AXIS_PACKET_FLOW
static unsigned default_link(void) {
    FILE *routes = fopen("/proc/net/route", "r");
    if (!routes) return 0;
    struct ifaddrs *list;
    if (getifaddrs(&list)) { fclose(routes); return 0; }
    unsigned best = UINT32_MAX, link = 0;
    char line[256], name[IFNAMSIZ];
    while (fgets(line, sizeof line, routes)) {
        unsigned dst, flags, metric, mask;
        if (sscanf(line, "%15s %x %*x %x %*u %*u %u %x", name, &dst, &flags, &metric, &mask) != 5 ||
            dst || mask || !(flags & RTF_UP) || (flags & RTF_REJECT) || metric >= best ||
            !strcmp(name, device)) continue;
        for (struct ifaddrs *it = list; it; it = it->ifa_next) {
            if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || strcmp(it->ifa_name, name) ||
                !(it->ifa_flags & IFF_UP) || !(it->ifa_flags & IFF_RUNNING)) continue;
            unsigned index = if_nametoindex(name);
            if (index) { link = index; best = metric; }
            break;
        }
    }
    freeifaddrs(list);
    fclose(routes);
    return link;
}
#endif
int watch_network(void) {
    struct sockaddr_nl addr = {
        .nl_family = AF_NETLINK,
        .nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR |
                     RTMGRP_IPV4_ROUTE | RTMGRP_IPV6_ROUTE
    };
    int fd = nonblock(socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE));
    if (fd >= 0 && bind(fd, (struct sockaddr *)&addr, sizeof addr)) { close(fd); return -1; }
    return fd;
}
static int changed(const char *buf, unsigned size) {
    for (const struct nlmsghdr *h = (const void *)buf; NLMSG_OK(h, size); h = NLMSG_NEXT(h, size)) {
        if (NLMSG_ALIGN(h->nlmsg_len) > size) break;
        switch (h->nlmsg_type) {
            case RTM_NEWADDR: case RTM_DELADDR: case RTM_NEWLINK: case RTM_DELLINK:
                return 1;
            case RTM_NEWROUTE: case RTM_DELROUTE:
                if (h->nlmsg_len >= NLMSG_LENGTH(sizeof(struct rtmsg)) &&
                    !((const struct rtmsg *)NLMSG_DATA(h))->rtm_dst_len) return 1;
        }
    }
    return 0;
}
#endif
void unwatch_network(int fd) {
#ifdef _WIN32
    if (route_notice) CancelMibChangeNotify2(route_notice);
    if (address_notice) CancelMibChangeNotify2(address_notice);
    if (wake[1] >= 0) socket_close(wake[1]);
#endif
    if (fd >= 0) socket_close(fd);
}
void network_event(int fd) {
    union { uint64_t alignment; char data[8192]; } buf;
    int refresh = 0;
    for (int i = 0; i < WINDOW; i++) {
        int n = recv(fd, buf.data, sizeof buf.data, 0);
        if (n <= 0) break;
        refresh |= changed(buf.data, n);
    }
    if (!refresh) return;
#ifndef AXIS_PACKET_FLOW
    if (options.selected) {
        unsigned link = default_link();
        // Do not unbind first: no usable route during handoff is normal.
        if (link && pin_socket(udp[0], link)) {
            uplink = link;
            filter_rebind();
        }
    }
#endif
    connect_network_changed();
}
#endif
