// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Exercise the same state machine as PacketFlow and the Mac service.
#undef NDEBUG
#include <assert.h>
#include "exit_tcp.h"

static int available = 2, calls, send_ok = 1;
int exit_observers(Addr *out, int cap) {
    assert(cap == OBSERVERS);
    for (int i = 0; i < available; i++) {
        out[i].v4.sin_family = AF_INET;
        out[i].v4.sin_port = htons(3478);
        out[i].v4.sin_addr.s_addr = htonl(0xac180001 + i);
    }
    return available;
}
static int send_check(Addr *a, const uint8_t *q, size_t n) {
    assert(ntohs(a->v4.sin_port) == 3478 && n == 20 && q[1] == 1);
    calls++;
    return send_ok;
}
_Noreturn void net_fail(const char *s) { fprintf(stderr, "%s\n", s); abort(); }
static Addr local;
static int usable = 1;
int exit_brokers(Addr *out, int cap) {
    assert(cap == 2);
    out[0] = local;
    return usable;
}
int tunnel_socket(const char *dev, int kind) {
    assert(!strcmp(dev,"test") && kind == SOCK_STREAM);
    return nonblock(socket(AF_INET,kind,0));
}
static void desktop(void) {
    int fd = socket(AF_INET,SOCK_STREAM,0);
    local.v4.sin_family = AF_INET;
    local.v4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t n = sizeof local.v4;
    assert(fd >= 0 && !bind(fd,&local.sa,n) && !listen(fd,1) && !getsockname(fd,&local.sa,&n));
    ExitCheck c = {.demand=1};
    ExitTCP tcp = {0};
    int64_t t = PATH_LEASE_MS;
    check_desktop_exit(&c,&tcp,t,t,"test",send_check);
    assert(c.round==1 && !tcp.count);
    t += NOTICE_MS;
    check_desktop_exit(&c,&tcp,t,t,"test",send_check);
    if (tcp.count) {
        assert(poll(tcp.sockets,tcp.count,1000)>0);
        check_desktop_exit(&c,&tcp,t+1,t,"test",send_check);
    }
    assert(c.state == INTERNET_ONLINE && !tcp.count);
    close(fd);
    // An empty list (including proxy-generated addresses) must not
    // convert UDP filtering alone into an outage notification.
    usable = 0;
    c = (ExitCheck){.demand=1};
    for (int i=0; i<3; i++,t+=NOTICE_MS) check_desktop_exit(&c,&tcp,t,t,"test",send_check);
    assert(c.state == INTERNET_UNKNOWN && !tcp.count);
    // A change of exit or a disappearing peer cancels pending checks.
    int pair[2];
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    tcp.sockets[0]=(struct pollfd){pair[0],POLLOUT,0};
    tcp.count=1;
    c.round=2;
    check_desktop_exit(&c,&tcp,t,0,"test",send_check);
    assert(c.state==INTERNET_UNKNOWN && !tcp.count && fcntl(pair[0],F_GETFD)<0);
    close(pair[1]);
    puts("Desktop: UDP filtered with reachable TCP, no independent target, lost path passed");
}
int main(void) {
    ExitCheck c = {0};
    int64_t t = PATH_LEASE_MS;
    exit_check(&c, t, t, send_check);
    assert(!calls && c.state == INTERNET_UNKNOWN);
    c.demand = 1;
    available = 1;
    exit_check(&c, t, t, send_check);
    assert(!calls && c.state == INTERNET_UNKNOWN);
    available = 2;
    c.demand = 1;
    t += NOTICE_MS;
    exit_check(&c, t, t, send_check);
    assert(calls == 2 && c.state == INTERNET_CHECKING);
    uint8_t reply[20];
    memcpy(reply, c.query[0], sizeof reply);
    reply[0] = 1;
    assert(!exit_response(&c, t, &c.targets[1], reply, sizeof reply));
    assert(!exit_response(&c, t, &c.targets[0], reply, sizeof reply - 1));
    t += NOTICE_MS;
    exit_check(&c, t, t, send_check);
    assert(calls == 4 && c.state == INTERNET_CHECKING);
    t += NOTICE_MS;
    exit_check(&c, t, t, send_check);
    assert(c.state == INTERNET_OFFLINE);
    t += PATH_LEASE_MS;
    exit_check(&c, t, t, send_check);
    assert(calls == 4); // waiting for the next real request
    c.demand = 1;
    exit_check(&c, t, t, send_check);
    assert(calls == 6 && c.state == INTERNET_OFFLINE);
    assert(!exit_response(&c, t, &c.targets[0], reply, sizeof reply));
    memcpy(reply+4, c.query[0]+4, 16);
    assert(exit_response(&c, t, &c.targets[0], reply, sizeof reply));
    assert(c.state == INTERNET_ONLINE);
    t += PATH_LEASE_MS;
    exit_check(&c, t, t, send_check);
    assert(c.state == INTERNET_UNKNOWN && calls == 6);
    c.demand = 1;
    exit_check(&c, t, t, send_check);
    exit_check(&c, t + NOTICE_MS, 0, send_check);
    assert(!c.round && c.state == INTERNET_UNKNOWN);
    c.demand = 1;
    send_ok = 0;
    exit_check(&c, t, t, send_check);
    assert(c.state == INTERNET_UNKNOWN && !c.round);
    c.demand = 1;
    send_ok = 1;
    t += NOTICE_MS;
    exit_check(&c, t, t, send_check);
    exit_success(&c, t+1);
    assert(c.state == INTERNET_ONLINE && !c.round);
    // A proxy on the exit drops the first two services. The last one still answers.
    available = OBSERVERS;
    c = (ExitCheck){.demand=1};
    calls = 0;
    exit_check(&c, t, t, send_check);
    assert(calls == OBSERVERS && c.state == INTERNET_CHECKING);
    memcpy(reply+4, c.query[OBSERVERS-1]+4, 16);
    assert(exit_response(&c, t, &c.targets[OBSERVERS-1], reply, sizeof reply));
    assert(c.state == INTERNET_ONLINE);
    available = 2;
    puts("Exit demand, retries, response matching, recovery, idle and missing path passed");
    desktop();
}
