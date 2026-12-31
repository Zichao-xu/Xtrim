// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// A mobile host can enumerate addresses while denying the interface index.
// Exercise the actual scanner and path slots without accessing a real NIC.
#undef NDEBUG
#define getifaddrs lab_interfaces
#define freeifaddrs lab_free
#define if_nametoindex lab_index
#include "paths.c"
#include <assert.h>

static struct ifaddrs nic;
static const ConnectHost client = {.uplinks=1};
static Peer list[2];
int lab_interfaces(struct ifaddrs **out) { *out=&nic; return 0; }
void lab_free(struct ifaddrs *unused) {}
unsigned lab_index(const char *name) { errno=EACCES; return 0; }
_Noreturn void net_fail(const char *why) { fprintf(stderr,"%s\n",why); abort(); }

static void check(int f) {
    Addr source = {0}, target = {0};
    source.sa.sa_family = target.sa.sa_family = family(f);
    assert(inet_pton(family(f), f ? "fd46::2" : "172.23.46.2",ipbytes(&source)) == 1);
    assert(inet_pton(family(f), f ? "fd46::3" : "172.23.46.3",ipbytes(&target)) == 1);
    nic = (struct ifaddrs){.ifa_name="wlan0",.ifa_flags=IFF_UP|IFF_RUNNING,
                           .ifa_addr=&source.sa,.ifa_netmask=&source.sa};
    udp[f] = 0;
    scan_uplinks();
    assert(connect_local_network() == 1);
    Path *p = &links[1].paths[f];
    p->endpoint = target;
    if (f) p->endpoint.local6 = source.v6.sin6_addr;
    else p->endpoint.local = source.v4.sin_addr;
    p->proved = now;
    p->deadline = now+DEADLINE;
    p->outstanding = 1;
    scan_uplinks();
    assert(p->deadline == now+DEADLINE && p->outstanding == 1);
    assert(!p->endpoint.link && !p->endpoint.auxiliary);
    Path empty = {0};
    for (int k=0; k<uplink_count[f]; k++) try_source(1,f,&empty,uplinks[f]+k,target);
    assert(!occupied[1][f]);
    nic.ifa_flags = 0;
    scan_uplinks();
    assert(!connect_local_network() && !p->deadline && !p->outstanding);
    udp[f] = -1;
}
int main(void) {
    peers=list; host=&client; npeers=2; self=0; now=NOTICE_MS;
    check(0); check(1);
    puts("Hidden interface index preserves a proved address only while present");
}
