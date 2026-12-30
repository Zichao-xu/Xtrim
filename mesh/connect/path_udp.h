// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// A wildcard socket may receive a check on one address and reply from
// another. A NAT that admitted only the first address drops that reply.
// Keep the local address with the remote endpoint. Only a path that
// explicitly probes another uplink supplies a separate interface index.
#pragma once
#ifdef _WIN32
#include <mswsock.h>
static LPFN_WSARECVMSG read_message;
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
    unsigned char data[CONTROL_SPACE(sizeof(struct in_pktinfo))];
} PacketInfo;
static int enable_pktinfo(int fd) {
#ifdef _WIN32
    GUID id = WSAID_WSARECVMSG;
    DWORD n;
    if (WSAIoctl(fd, SIO_GET_EXTENSION_FUNCTION_POINTER, &id, sizeof id,
                 &read_message, sizeof read_message, &n, NULL, NULL)) return 0;
#endif
    int one = 1;
    return !setsockopt(fd, IPPROTO_IP, IP_PKTINFO, (const char *)&one, sizeof one);
}
static ssize_t receive_v4(int fd, Addr *a, void *data, size_t len) {
    PacketInfo info;
#ifdef _WIN32
    WSABUF buf = {(ULONG)len, data};
    WSAMSG msg = {&a->sa, sizeof a->v4, &buf, 1, {sizeof info.data, (char *)info.data}, 0};
    DWORD n;
    if (read_message(fd, &msg, &n, NULL, NULL)) return -1;
    Control *c = WSA_CMSG_FIRSTHDR(&msg);
#else
    struct iovec buf = {data, len};
    struct msghdr msg = {.msg_name=&a->sa, .msg_namelen=sizeof a->v4, .msg_iov=&buf,
                         .msg_iovlen=1, .msg_control=info.data, .msg_controllen=sizeof info.data};
    ssize_t n = recvmsg(fd, &msg, 0);
    if (n < 0) return n;
    Control *c = CMSG_FIRSTHDR(&msg);
#endif
    // Only IP_PKTINFO is enabled on this socket. Broadcast discovery
    // creates a separate candidate, with no source address of its own.
    if (c && c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO &&
        c->cmsg_len == CONTROL_LEN(sizeof(struct in_pktinfo))) {
        struct in_pktinfo pkt;
        memcpy(&pkt, CONTROL_DATA(c), sizeof pkt);
        if (private_v4(ntohl(pkt.ipi_addr.s_addr)) ||
            (host->uplinks && (ntohl(pkt.ipi_addr.s_addr) >> 28) < 14)) a->local = pkt.ipi_addr;
        if (host->uplinks && a->local.s_addr) a->link = pkt.ipi_ifindex;
    }
    return n;
}
static int send_from_v4(int fd, Addr *a, const void *data, size_t len) {
    PacketInfo info = {0};
    Control *c = &info.align;
    c->cmsg_level = IPPROTO_IP;
    c->cmsg_type = IP_PKTINFO;
    c->cmsg_len = CONTROL_LEN(sizeof(struct in_pktinfo));
    struct in_pktinfo pkt = {0};
    pkt.ipi_ifindex = a->link;
#ifdef _WIN32
    pkt.ipi_addr = a->local;
    memcpy(CONTROL_DATA(c), &pkt, sizeof pkt);
    WSABUF buf = {(ULONG)len, (char *)data};
    WSAMSG msg = {&a->sa, sizeof a->v4, &buf, 1, {sizeof info.data, (char *)info.data}, 0};
    DWORD n;
    return !WSASendMsg(fd, &msg, 0, &n, NULL, NULL) && n == len;
#else
    pkt.ipi_spec_dst = a->local;
    memcpy(CONTROL_DATA(c), &pkt, sizeof pkt);
    struct iovec buf = {(void *)data, len};
    struct msghdr msg = {.msg_name=&a->sa, .msg_namelen=sizeof a->v4, .msg_iov=&buf,
                         .msg_iovlen=1, .msg_control=info.data, .msg_controllen=sizeof info.data};
    return sendmsg(fd, &msg, 0) == (ssize_t)len;
#endif
}
