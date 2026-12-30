// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// Real platform socket APIs, no external destinations or route changes.
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#if defined(__APPLE__) && !defined(__APPLE_USE_RFC_3542)
#define __APPLE_USE_RFC_3542
#endif
#include "paths.h"
#include "path_udp.h"

static const ConnectHost client = {.uplinks=1};
const ConnectHost *host = &client;
_Noreturn void net_fail(const char *why) {
#ifdef _WIN32
    fprintf(stderr,"%s (WSA %d)\n",why,WSAGetLastError());
#else
    perror(why);
#endif
    exit(1);
}
static int endpoint(int f, Addr *a) {
    int fd = (int)socket(family(f),SOCK_DGRAM,0);
    CHECK(fd >= 0 && enable_pktinfo(fd,f),"packet info unavailable");
    a->sa.sa_family = family(f);
    CHECK(inet_pton(family(f),f ? "::1" : "127.0.0.1",ipbytes(a))==1,"parse loopback");
    socklen_t len = addrsize(f);
    CHECK(!bind(fd,&a->sa,len) && !getsockname(fd,&a->sa,&len),"bind loopback");
    return fd;
}
static void check(int f) {
    Addr a = {0}, b = {0}, src = {0};
    int left = endpoint(f,&a), right = endpoint(f,&b);
    CHECK(sendto(left,"A",1,0,&b.sa,addrsize(f))==1,"send loopback");
    unsigned link = 0;
    for (int j=0; j<2; j++) {
        int fd = j ? left : right;
        Addr *expected = j ? &b : &a;
        struct pollfd event = {fd,POLLIN,0};
        char msg[8];
        CHECK(poll(&event,1,PATH_CHECK_MS)==1 && (event.revents&POLLIN),"missing loopback reply");
        src = (Addr){0};
        CHECK(receive_udp(f,fd,&src,msg,sizeof msg)==1 && msg[0]=='A'+j,"receive loopback");
        CHECK(equal(&src,expected) && src.link && (!link || src.link==link),"wrong receive interface");
        CHECK(f ? IN6_IS_ADDR_LOOPBACK(&src.local6) : src.local.s_addr==htonl(INADDR_LOOPBACK),
              "wrong local destination");
        link = src.link;
        if (!j) CHECK(send_from(f,fd,&src,"B",1),"reply with explicit interface and source");
    }
    socket_close(left);
    socket_close(right);
    printf("IPv%d packet info and interface-bound loopback reply passed\n", f ? 6 : 4);
}
int main(void) {
#ifdef _WIN32
    WSADATA data;
    CHECK(!WSAStartup(MAKEWORD(2,2),&data),"Winsock initialization");
#endif
    check(0);
    check(1);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
