// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// A wildcard socket may receive a check on one address and reply from
// another. A NAT that admitted only the first address drops that reply.
// Preserve the local destination and, for multiple uplinks, its interface.
#pragma once
#ifdef _WIN32
#include <mswsock.h>
static LPFN_WSARECVMSG read_message[FAMILIES];
typedef WSACMSGHDR Control;
#define CONTROL_SPACE WSA_CMSG_SPACE
#define CONTROL_LEN WSA_CMSG_LEN
#define CONTROL_DATA WSA_CMSG_DATA
#else
typedef struct cmsghdr Control;
#define CONTROL_SPACE CMSG_SPACE
#define CONTROL_LEN CMSG_LEN
#define CONTROL_DATA CMSG_DATA
#endif
typedef union {
    Control align;
    unsigned char v4[CONTROL_SPACE(sizeof(struct in_pktinfo))];
    unsigned char v6[CONTROL_SPACE(sizeof(struct in6_pktinfo))];
} PacketInfo;
static int enable_pktinfo(int fd, int f) {
#ifdef _WIN32
    GUID id = WSAID_WSARECVMSG;
    LPFN_WSARECVMSG receive;
    DWORD n;
    if (WSAIoctl(fd, SIO_GET_EXTENSION_FUNCTION_POINTER, &id, sizeof id,
                 &receive, sizeof receive, &n, NULL, NULL)) return 0;
    read_message[f] = receive;
    int option6 = IPV6_PKTINFO;
#else
    int option6 = IPV6_RECVPKTINFO;
#endif
    int one = 1;
    return !setsockopt(fd, f ? IPPROTO_IPV6 : IPPROTO_IP, f ? option6 : IP_PKTINFO,
                       (const char *)&one, sizeof one);
}
static ssize_t receive_udp(int f, int fd, Addr *a, void *data, size_t len) {
    PacketInfo info;
#ifdef _WIN32
    WSABUF buf = {(ULONG)len, data};
    WSAMSG msg = {&a->sa, addrsize(f), &buf, 1, {sizeof info, (char *)&info}, 0};
    DWORD n;
    if (read_message[f](fd, &msg, &n, NULL, NULL)) return -1;
    Control *c = WSA_CMSG_FIRSTHDR(&msg);
#else
    struct iovec buf = {data, len};
    struct msghdr msg = {.msg_name=&a->sa, .msg_namelen=addrsize(f), .msg_iov=&buf,
                         .msg_iovlen=1, .msg_control=&info, .msg_controllen=sizeof info};
    ssize_t n = recvmsg(fd, &msg, 0);
    if (n < 0) return n;
    Control *c = CMSG_FIRSTHDR(&msg);
#endif
    // Packet info is the only enabled control message on either socket.
    if (!c) return n;
    if (f && c->cmsg_level == IPPROTO_IPV6 && c->cmsg_type == IPV6_PKTINFO &&
        c->cmsg_len == CONTROL_LEN(sizeof(struct in6_pktinfo))) {
        struct in6_pktinfo pkt;
        memcpy(&pkt, CONTROL_DATA(c), sizeof pkt);
        if (host->uplinks && !IN6_IS_ADDR_UNSPECIFIED(&pkt.ipi6_addr) &&
            !IN6_IS_ADDR_MULTICAST(&pkt.ipi6_addr) && !IN6_IS_ADDR_V4MAPPED(&pkt.ipi6_addr)) {
            a->local6 = pkt.ipi6_addr;
            a->link = pkt.ipi6_ifindex;
        }
    } else if (!f && c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO &&
               c->cmsg_len == CONTROL_LEN(sizeof(struct in_pktinfo))) {
        struct in_pktinfo pkt;
        memcpy(&pkt, CONTROL_DATA(c), sizeof pkt);
        if (private_v4(ntohl(pkt.ipi_addr.s_addr)) ||
            (host->uplinks && (ntohl(pkt.ipi_addr.s_addr) >> 28) < 14)) a->local = pkt.ipi_addr;
        if (host->uplinks && a->local.s_addr) a->link = pkt.ipi_ifindex;
    }
    return n;
}
static int send_from(int f, int fd, Addr *a, const void *data, size_t len) {
    PacketInfo info = {0};
    Control *c = &info.align;
    unsigned space = f ? sizeof info.v6 : sizeof info.v4;
    if (f) {
        struct in6_pktinfo pkt = {.ipi6_addr=a->local6, .ipi6_ifindex=a->link};
        c->cmsg_level = IPPROTO_IPV6;
        c->cmsg_type = IPV6_PKTINFO;
        c->cmsg_len = CONTROL_LEN(sizeof pkt);
        memcpy(CONTROL_DATA(c), &pkt, sizeof pkt);
    } else {
        struct in_pktinfo pkt = {.ipi_ifindex=a->link};
        c->cmsg_level = IPPROTO_IP;
        c->cmsg_type = IP_PKTINFO;
        c->cmsg_len = CONTROL_LEN(sizeof pkt);
#ifdef _WIN32
        pkt.ipi_addr = a->local;
#else
        pkt.ipi_spec_dst = a->local;
#endif
        memcpy(CONTROL_DATA(c), &pkt, sizeof pkt);
    }
#ifdef _WIN32
    WSABUF buf = {(ULONG)len, (char *)data};
    WSAMSG msg = {&a->sa, addrsize(f), &buf, 1, {space, (char *)&info}, 0};
    DWORD n;
    return !WSASendMsg(fd, &msg, 0, &n, NULL, NULL) && n == len;
#else
    struct iovec buf = {(void *)data, len};
    struct msghdr msg = {.msg_name=&a->sa, .msg_namelen=addrsize(f), .msg_iov=&buf,
                         .msg_iovlen=1, .msg_control=&info, .msg_controllen=space};
    return sendmsg(fd, &msg, 0) == (ssize_t)len;
#endif
}
