// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// One virtual clock, two ends of a real Mesh repair exchange, no sockets.
#undef NDEBUG
#include <assert.h>
#include "transport.h"
static Policy roster = {.count = 4};
const Policy *network=&roster;
uint8_t psk[SLOTS][32];
int64_t now=1;
static int loss[SLOTS];
static double rtt=5;
double connect_rtt(int i) { (void)i; return rtt; }
static uint64_t route[SLOTS]={0,1,2,3};
uint64_t connect_quality(int i,int *weak) { *weak=loss[i]; return route[i]; }
static struct packet { int to; size_t n; uint8_t b[2048]; } q[4096];
static int count,head,got;
static uint8_t data[1452]={AXIS_MSG_DATA,AXIS_PROTOCOL_VERSION};
int connect_direct(int i,const void *p,size_t n) {
    assert(count<4096 && n<=sizeof q[0].b);
    struct packet *b=&q[count++];
    b->to=i==1?2:1; b->n=n; memcpy(b->b,p,n);
    return 1;
}
static void deliver_record(int i,const uint8_t *p,size_t n) {
    assert(i==2 && n==sizeof data && p[4]==(uint8_t)got);
    assert(!memcmp(p+5,data+5,n-5)); got++;
}
_Noreturn void net_fail(const char *msg) { fprintf(stderr,"%s\n",msg); abort(); }
#include "repair.h"
static void drain(void) {
    while (head<count) {
        struct packet *p=&q[head++];
        assert(repair_input(p->to,p->b,p->n));
    }
}
// A healthy, high-latency path cannot answer before one RTT. Deliver
// every frame including feedback on the virtual clock without losses.
static void delayed_feedback(int ms) {
    int64_t due[4096];
    count=head=got=0;
    rtt=ms;
    loss[1]=0;
    assert(!repair_put(1,data,sizeof data,1));
    repair_tick(1); drain();
    assert(repair[1].codec && repair[2].codec);
    int scheduled=count;
    for (int j=0;j<10;j++) {
        data[4]=(uint8_t)j;
        assert(repair_put(1,data,sizeof data,1));
    }
    for (int t=0;t<2*ms;t++,now++) {
        repair_tick(1); repair_tick(2);
        while (scheduled<count) due[scheduled++]=now+ms/2;
        while (head<scheduled && due[head]<=now) {
            struct packet *p=&q[head++];
            assert(repair_input(p->to,p->b,p->n));
        }
    }
    kl_stats st;
    kl_get(repair[1].codec,&st);
    fprintf(stderr,"No loss, %d ms RTT: %llu sources, %llu resends, %d delivered\n",
            ms,(unsigned long long)st.sources,(unsigned long long)st.again,got);
    assert(got==10 && st.sources==10 && !st.again);
    repair_clear();
}
// No later data, no report. A cold first flight on the simulated LAN
// must recover once, even with the entire original block gone.
static void silent_start(void) {
    count=head=got=0;
    loss[1]=1;
    assert(!repair_put(1,data,sizeof data,1));
    repair_tick(1);
    drain();
    for (int j=0;j<10;j++) {
        data[4]=(uint8_t)j;
        assert(repair_put(1,data,sizeof data,1));
    }
    now+=10;
    repair_tick(1);
    head=count;
    for (int j=0;j<100 && got<10;j++) {
        now++;
        repair_tick(1);
        drain();
    }
    assert(got==10);
    kl_stats st;
    kl_get(repair[1].codec,&st);
    assert(st.timed==10 && st.again==st.timed);
    repair_clear();
}
// Erase an entire initial block including its parity. A report from the
// second block should trigger two separate sweeps of the missing range.
static void missing_block(void) {
    count=head=got=0;
    loss[1]=1;
    assert(!repair_put(1,data,sizeof data,1));
    repair_tick(1);
    drain();
    for (int j=0;j<16;j++) {
        if (j==8) {
            now+=30;
            repair_tick(1);
            head=count;
        }
        data[4]=(uint8_t)j;
        assert(repair_put(1,data,sizeof data,1));
    }
    drain();
    assert(!got);
    now+=10;
    repair_tick(2);
    int start=head;
    drain();
    int resent=0;
    for (int j=start;j<count;j++) {
        struct packet *p=&q[j];
        if (p->to==2 && p->b[3]=='D' && p->b[REPAIR_HEADER+1]==KL_SOURCE)
            assert(p->b[REPAIR_HEADER+8]==resent++%8);
    }
    assert(resent==16 && got==16);
    kl_stats st;
    kl_get(repair[1].codec,&st);
    assert(!st.timed && st.again==16);
    repair_clear();
}
// Exercise wraparound, renewals and ordered delivery across two full
// windows. Drop successive sources in the second half of the transfer.
static void bulk(void) {
    count=head=got=0;
    loss[1]=1;
    int sent=0, dropped=0;
    enum { total=2*KL_SLOTS };
    uint8_t seen[total]={0};
    assert(!repair_put(1,data,sizeof data,1));
    repair_tick(1);
    drain();
    for (int t=0; t<2*REPAIR_LEASE && got<total; t++) {
        now++;
        repair_tick(1);
        repair_tick(2);
        for (int j=0; j<4 && sent<total && !kl_full(repair[1].codec); j++) {
            data[4]=(uint8_t)sent++;
            assert(repair_put(1,data,sizeof data,1));
        }
        while (head<count) {
            struct packet *p=&q[head++];
            if (p->to==2 && p->b[3]=='D' && p->b[REPAIR_HEADER+1]==KL_SOURCE) {
                const uint8_t *id=p->b+REPAIR_HEADER+8;
                unsigned seq=id[0]+256u*id[1];
                assert(seq<total && !id[2] && !id[3]);
                if (!seen[seq] && (seq<KL_SLOTS ? seq%10==5 : seq%100<5)) {
                    seen[seq]=1;
                    dropped++;
                    continue;
                }
            }
            assert(repair_input(p->to,p->b,p->n));
        }
        count=head=0;
    }
    kl_stats s;
    kl_get(repair[2].codec,&s);
    assert(got==total && dropped>0 && s.rebuilt>0);
    printf("Bulk: %d delivered in order, %d drops, %llu rebuilt\n",got,dropped,(unsigned long long)s.rebuilt);
    repair_clear();
}
int main(void) {
    kl_setup();
    randombytes(psk[1],32);
    memcpy(psk[2],psk[1],32);
    randombytes(psk[3],32);
    randombytes(data+5,sizeof data-5);
    assert(!repair_put(1,data,sizeof data,1));
    repair_tick(1);
    assert(!count && !repair_memory);
    loss[1]=1;
    repair_tick(1);
    // No response from an old client. Ordinary data still goes through.
    assert(count==1 && !repair_put(1,data,sizeof data,1));
    // A quick retry may accept a delayed answer, but cannot extend the
    // original challenge deadline or start coding on its own.
    int64_t deadline=repair[1].asked;
    now+=RETRY_MS;
    repair_tick(1);
    assert(count==2 && repair[1].asked==deadline && !repair_memory);
    assert(q[0].n==q[1].n && !memcmp(q[0].b,q[1].b,q[0].n));
    head=count;
    now+=NOTICE_MS;
    repair_tick(1);
    drain();
    assert(repair[1].codec && repair[2].codec && !repair[3].codec);
    assert(repair_timeout(50)==50);
    assert(!repair_put(3,data,sizeof data,1) && !repair_put(1,data,sizeof data,0));
    // Throw away a source in the middle, let real reports and resends run.
    for (int j=0;j<12;j++) {
        data[4]=(uint8_t)j;
        assert(repair_put(1,data,sizeof data,1));
        if (j==2) head=count;
        drain();
    }
    for(int t=0;t<1000 && got<12;t++) {
        now++; repair_tick(1); repair_tick(2); drain();
    }
    assert(got==12);
    kl_stats s;
    kl_get(repair[1].codec,&s);
    assert(s.again || s.repairs);
    loss[1]=0;
    now+=REPAIR_LEASE+1;
    repair_tick(1); repair_tick(2);
    assert(!repair_memory && !repair_put(1,data,sizeof data,1));
    loss[1]=1;
    repair_tick(1); drain();
    assert(repair_memory);
    route[1]++;
    loss[1]=0;
    assert(!repair_put(1,data,sizeof data,1) && !repair[1].codec);
    route[2]=0;
    repair_tick(2);
    assert(!repair_memory);
    repair_clear();
    // Drop the third message. The first authenticated data frame carries
    // the same confirmation, so it cannot be lost merely because C was.
    now+=NOTICE_MS;
    route[2]=2;
    loss[1]=1;
    assert(!repair_put(1,data,sizeof data,1));
    repair_tick(1);
    for (int j=0;j<2;j++) {
        struct packet *p=&q[head++];
        assert(repair_input(p->to,p->b,p->n));
    }
    assert(head+1==count && q[head].b[3]=='C');
    head=count;
    data[4]=(uint8_t)got;
    assert(repair_put(1,data,sizeof data,1));
    // A mismatched selector or a damaged tag cannot activate a decoder.
    struct packet damaged=q[head];
    damaged.b[4]^=1;
    assert(repair_input(2,damaged.b,damaged.n) && !repair[2].codec);
    damaged=q[head];
    damaged.b[damaged.n-1]^=1;
    assert(repair_input(2,damaged.b,damaged.n) && !repair[2].codec);
    drain();
    assert(got==13 && repair[2].codec);
    // The receiver is missing the first of two records at expiry.
    // Both sender and receiver must be able to finish this block even
    // though neither may create a new one until the next confirmation.
    now+=10; repair_tick(2); drain();
    now=repair[1].ready-1;
    data[4]=13;
    assert(repair_put(1,data,sizeof data,1));
    struct packet delayed=q[head++];
    data[4]=14;
    assert(repair_put(1,data,sizeof data,1));
    drain();
    assert(got==13);
    now+=2;
    kl *inflight=repair[1].codec;
    repair_tick(1);
    repair_tick(2);
    assert(inflight==repair[1].codec && repair[2].codec);
    assert(!repair_put(1,data,sizeof data,1));
    assert(repair_input(delayed.to,delayed.b,delayed.n) && got==15);
    drain();
    assert(repair[1].codec==inflight && repair[1].ready>now);
    // Same pair, different verified route. The old path's decision is
    // invalid, but a reply already on the wire still closes its gap.
    now+=10; repair_tick(2); drain();
    data[4]=15;
    assert(repair_put(1,data,sizeof data,1));
    delayed=q[head++];
    data[4]=16;
    assert(repair_put(1,data,sizeof data,1));
    drain();
    assert(got==15);
    route[1]++; route[2]++;
    loss[1]=0;
    repair_tick(1); repair_tick(2);
    assert(!repair_put(1,data,sizeof data,1));
    assert(repair_input(delayed.to,delayed.b,delayed.n) && got==17);
    assert(repair[1].codec==inflight && repair[1].ready<=now);
    loss[1]=0;
    now+=2*REPAIR_LEASE+1;
    repair_tick(1); repair_tick(2);
    assert(!repair_memory);
    loss[1]=1;
    repair_clear();
    for (int i=1;i<SLOTS;i++) {
        if (!repair_open(i,(uint8_t[16]){1})) break;
        assert(repair_memory <= REPAIR_BUDGET);
    }
    assert(repair_memory && repair_memory + kl_size() > REPAIR_BUDGET);
    repair_clear();
    assert(!repair_memory);
    // A long sequence of short blocks should not round up to a full
    // duplicate for each source. Lose one in five first transmissions.
    count=head=got=0;
    now+=PATH_LEASE_MS;
    assert(!repair_put(1,data,sizeof data,1));
    repair_tick(1);
    drain();
    for (int t=0;t<4500;t++) {
        now++;
        if (t<2400 && !(t%10)) {
            data[4]=(uint8_t)(t/10);
            assert(repair_put(1,data,sizeof data,1));
        }
        repair_tick(1);
        repair_tick(2);
        while (head<count) {
            struct packet *p=&q[head++];
            if (p->b[3]=='D' && p->b[REPAIR_HEADER+1]==KL_SOURCE &&
                t<2400 && t%50==0) continue;
            assert(repair_input(p->to,p->b,p->n));
        }
    }
    kl_get(repair[1].codec,&s);
    printf("Short blocks: %d delivered, %llu parity, %llu resends\n",got,
        (unsigned long long)s.repairs,(unsigned long long)s.again);
    assert(got==240 && s.repairs && s.repairs*2<=s.sources);
    repair_clear();
    // A high RTT starts the exchange before the first missed probe.
    // Continuous clean delivery should then return to ordinary traffic.
    count=head=got=0;
    loss[1]=0;
    rtt=RETRY_MS;
    assert(!repair_put(1,data,sizeof data,1));
    repair_tick(1); drain();
    assert(repair[1].codec && repair[2].codec);
    for (int j=0;j<KL_SLOTS;j++) {
        data[4]=(uint8_t)j;
        if (!repair_put(1,data,sizeof data,1)) break;
        if (j%10==0) now++;
        repair_tick(2); drain();
        assert(got==j+1);
        count=head=0;
    }
    assert(got>0 && got<KL_SLOTS && kl_clean(repair[1].codec,repair_clock(),0));
    loss[1]=1;
    assert(repair_put(1,data,sizeof data,1));
    drain();
    // A stopped receiver must eventually backpressure the bridge.
    kl *sender=repair[1].codec;
    for (int j=0;j<KL_SLOTS && !kl_full(sender);j++)
        assert(!kl_put(sender,repair_clock(),data,sizeof data));
    assert(kl_full(sender) && kl_put(sender,repair_clock(),data,sizeof data));
    repair_clear();
    delayed_feedback(150);
    delayed_feedback(400);
    rtt=5;
    missing_block();
    silent_start();
    bulk();
    printf("Automatic repair passed: clean, legacy, two members, erasure, recovery, route change; %zu bytes/active peer\n",kl_size());
}
