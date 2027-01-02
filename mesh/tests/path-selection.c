// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// Exercise the real route chooser with a frozen clock and no sockets.
#undef NDEBUG
#include "paths.c"
#include <assert.h>

static int received;
static void input(int i,const uint8_t *data,size_t n) { assert(i==1 && n==4); received++; }
static const ConnectHost client = {.receive=input};
static Peer list[2];
_Noreturn void net_fail(const char *why) { fprintf(stderr,"%s\n",why); abort(); }
void signal_retry(void) {}
int ice_direct(int i) { return 0; }
int ice_send(int i,const uint8_t *data,size_t n) { return 0; }

static Path live(double ms) {
    return (Path){.rtt=ms, .proved=now, .deadline=now+DEADLINE, .expires=now+LEASE};
}
static void delayed(Path *p) {
    p->outstanding=2;
    p->probes[1].sent=now-INTERVAL-ACTIVE_INTERVAL;
    p->probes[0].sent=now-INTERVAL;
    p->proved=p->probes[1].sent-1;
}
int main(void) {
    peers=list; host=&client; npeers=2; self=0; now=LEASE;
    Link *l=links+1;
    Path *v4=l->paths, *v6=v4+1;
    // IPv6 has a better historical score, but two late probes.
    *v4=live(138); *v6=live(127); l->active=1;
    v4->loss=.288;
    delayed(v6);
    // Two fast probes can be late while the current proof is still
    // fresh. An extra copy is allowed, changing the route is premature.
    select_path(1);
    assert(l->active==1);
    now+=ACTIVE_INTERVAL;
    int changes=0;
    for (int i=0;i<208;i++) {
        int before=l->active;
        select_path(1);
        changes+=before!=l->active;
    }
    fprintf(stderr,"Frozen observations: %d change(s) in 208 decisions\n",changes);
    assert(changes==1 && l->active==0);
    // Even if the stale path would win the score outright, it must
    // answer again before it can displace the working path.
    v4->loss=.6;
    select_path(1);
    assert(l->active==0);
    // Both late: do not oscillate. A lost proof still withdraws at expiry.
    delayed(v4);
    select_path(1);
    assert(l->active==0);
    v4->deadline=now;
    select_path(1);
    assert(l->active==1);
    v6->deadline=now;
    select_path(1);
    assert(l->active<0);
    // Two earlier missed probes alone should not outweigh similar RTT.
    *v4=live(138); *v6=live(127); l->active=0;
    v4->loss=.288;
    select_path(1);
    assert(l->active==0);
    v4->loss=.6;
    v6->proved=now-1;
    select_path(1);
    assert(l->active==0);
    v6->proved=now;
    select_path(1);
    assert(l->active==1);
    // Fresh, substantially better route still wins.
    *v4=live(400); *v6=live(90); l->active=0;
    select_path(1);
    assert(l->active==1);
    puts("Stable dual-stack choice and real expiry passed");

    // The backup is usable but hasn't answered since the last primary
    // proof. It can carry authenticated records without taking over.
    Standby spare={.addr.v4.sin_family=AF_INET,.rtt=120};
    spare.addr.v4.sin_addr.s_addr=inet_addr("192.0.2.21");
    alternatives[1][0]=&spare;
    occupied[1][0]=1;
    *v4=live(130);
    v4->endpoint.v4.sin_family=AF_INET;
    v4->endpoint.v4.sin_addr.s_addr=inet_addr("192.0.2.20");
    delayed(v4);
    spare.proved=v4->proved-1;
    choose_uplink(1,0,v4);
    assert(!equal(&v4->endpoint,&spare.addr) && v4->outstanding==2);
    Addr remote=spare.addr;
    uint8_t frame[]="XL2D";
    assert(uplink_input(0,&remote,frame,4) && received==1);
    spare.proved=0;
    assert(!uplink_input(0,&remote,frame,4) && received==1);
    spare.proved=now;
    choose_uplink(1,0,v4);
    assert(!equal(&v4->endpoint,&remote) && v4->outstanding==2);
    now+=ACTIVE_INTERVAL;
    choose_uplink(1,0,v4);
    assert(equal(&v4->endpoint,&remote) && !v4->outstanding);
    puts("Standby freshness, verified repair dispatch and promotion passed");
}
