// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Mesh owns the physical route. E061 carries opaque AXIS datagrams here,
// outside the platform driver. AXIS still authenticates every recovered
// record, checks its replay window and applies the signed source policy.
#pragma once
#include "klink.h"

enum {
    // The peer can miss a refresh and still answer the next one.
    REPAIR_LEASE = 2 * NOTICE_MS + PATH_CHECK_MS,
    // A single v71 peer used ~13 MiB. Bound the entire worker to that
    // working set, including on phones. Clean paths have no packet queues.
    REPAIR_BUDGET = 13 * 1024 * 1024,
    REPAIR_BURST = 64, // one existing bridge read batch
    REPAIR_TAG = AXIS_HASH_LEN
};
typedef struct {
    uint8_t magic[4], src[16], dst[16], challenge[16];
} RepairHeader;
typedef struct {
    uint64_t route, wake;
    int64_t ask, answer, asked, offered, ready, idle, report, drain;
    uint8_t local[16], remote[16], query[16], offer[16], candidate[16], proof[16];
    kl *codec;
} Repair;

static Repair repair[SLOTS];
static size_t repair_memory;

static void repair_report(int i, const char *reason) {
    kl_stats s;
    kl_get(repair[i].codec,&s);
    fprintf(stderr,"Mesh repair peer %d %s: sent %llu parity %llu resent %llu rebuilt %llu refused %llu\n",
            i,reason,(unsigned long long)s.sources,(unsigned long long)s.repairs,
            (unsigned long long)s.again,(unsigned long long)s.rebuilt,(unsigned long long)s.refused);
}
static void repair_stop(int i, const char *reason) {
    Repair *r = repair+i;
    if (r->codec) {
        repair_report(i,reason);
        free(r->codec);
        repair_memory -= kl_size();
    }
    *r = (Repair){0};
}
static void repair_clear(void) {
    for (int i=0; i<SLOTS; i++) repair_stop(i,"reset");
}
static uint64_t repair_clock(void) { return (uint64_t)now * 1000000; }
static int repair_path(int i, int *weak) {
    Repair *r = repair+i;
    uint64_t route = has_pair(i) ? connect_quality(i,weak) : 0;
    if (r->route != route) {
        if (route && r->codec && r->drain>now) {
            // Same authenticated pair, different verified leg. Keep the
            // data tokens until the old flight drains. Invalidate both
            // pending challenges and require a fresh send decision.
            repair_report(i,"handover");
            kl_repath(r->codec);
            r->route=route;
            if (r->ready>now) r->ready=now;
            r->ask=r->answer=r->asked=r->offered=0;
            memset(r->proof,0,sizeof r->proof);
            return 1;
        }
        repair_stop(i,"path changed");
        if (route) {
            r->route = route;
            randombytes(r->local,sizeof r->local);
        }
    }
    return route != 0;
}
static void repair_tag(int i, const void *msg, size_t n, uint8_t out[REPAIR_TAG]) {
    static const char purpose[] = "Xtrim sealed record repair v1";
    axis_hmac(out,psk[i],32,purpose,sizeof purpose-1,msg,n);
}
static int repair_send(int i, char kind, const uint8_t *dst, const uint8_t *challenge,
                       const uint8_t *frame, size_t n) {
    uint8_t b[sizeof(RepairHeader)+KL_FRAME_MAX+REPAIR_TAG];
    RepairHeader h = {.magic={'X','L','1',(uint8_t)kind}};
    memcpy(h.src,repair[i].local,sizeof h.src);
    if (dst) memcpy(h.dst,dst,sizeof h.dst);
    if (challenge) memcpy(h.challenge,challenge,sizeof h.challenge);
    memcpy(b,&h,sizeof h);
    if (n) memcpy(b+sizeof h,frame,n);
    n += sizeof h;
    repair_tag(i,b,n,b+n);
    return connect_direct(i,b,n+REPAIR_TAG) == 1;
}
static int repair_open(int i, const uint8_t remote[16]) {
    Repair *r = repair+i;
    if (!r->codec) {
        if (repair_memory + kl_size() > REPAIR_BUDGET) return 0;
        r->codec = calloc(1,kl_size());
        if (!r->codec) return 0;
        repair_memory += kl_size();
    }
    if (memcmp(r->remote,remote,16)) {
        uint16_t epoch;
        randombytes((uint8_t *)&epoch,sizeof epoch);
        kl_reset(r->codec,epoch);
        kl_records(r->codec);
        r->wake = 0;
        r->drain = 0;
        r->report = now + PATH_LEASE_MS;
        memset(r->proof,0,sizeof r->proof);
        memcpy(r->remote,remote,16);
        fprintf(stderr,"Mesh repair peer %d negotiated on route %llu\n",i,(unsigned long long)r->route);
    }
    return 1;
}
static void repair_flush(int i) {
    Repair *r=repair+i;
    uint8_t frame[KL_FRAME_MAX];
    for (int j=0;j<REPAIR_BURST;j++) {
        size_t n=kl_poll(r->codec,repair_clock(),frame,&r->wake);
        if (!n) return;
        if (!repair_send(i,'D',r->remote,r->proof,frame,n)) break;
    }
    r->wake=repair_clock()+1000000;
}
// Q asks to repair this route, A proves the other end implements it, C
// confirms the current pair of route tokens. Heartbeats refresh a lease.
// No answer (including old peers) means ordinary delivery throughout.
static void repair_tick(int i) {
    Repair *r=repair+i;
    int weak=0;
    if (!repair_path(i,&weak)) return;
    // Expiry stops new coding immediately. In-flight blocks can outlive
    // the lease, but neither data nor an unanswered query may retain a
    // decoder indefinitely. A changed path was already cleared above.
    if (r->codec && now >= r->ready && (now >= r->ready + REPAIR_LEASE ||
        (now >= r->drain && now >= r->offered && now >= r->asked))) {
        repair_stop(i,"lease ended");
        return;
    }
    if (weak && now < r->idle && now >= r->ask && (r->codec || repair_memory+kl_size() <= REPAIR_BUDGET)) {
        randombytes(r->query,sizeof r->query);
        r->asked=now+PATH_CHECK_MS;
        // Retry an unanswered renewal as soon as its proof window closes.
        r->ask=now+(r->codec ? PATH_CHECK_MS : NOTICE_MS);
        repair_send(i,'Q',NULL,r->query,NULL,0);
    }
    if (r->codec && now>=r->report) {
        repair_report(i,"active");
        r->report=now+PATH_LEASE_MS;
    }
    if (r->codec && r->wake && r->wake <= repair_clock()) repair_flush(i);
}
int repair_timeout(int delay) {
    for (int i=0;i<network->count;i++) {
        uint64_t t=repair[i].wake;
        if (t) {
            int64_t ms=(int64_t)((t+999999)/1000000)-now;
            if (ms<=0) return 0;
            if (ms<delay) delay=(int)ms;
        }
    }
    return delay;
}
static int repair_put(int i, const uint8_t *packet, size_t n, int demand) {
    Repair *r=repair+i;
    int weak;
    if (!demand || n<=AXIS_OVERHEAD || n>KL_PKT_MAX || axis_msg_type(packet,n)!=AXIS_MSG_DATA || !repair_path(i,&weak)) return 0;
    r->idle=now+PATH_LEASE_MS;
    if (!r->codec || now>=r->ready) return 0;
    if (kl_put(r->codec,repair_clock(),packet,(uint32_t)n)) return 0;
    r->drain=now+REPAIR_LEASE;
    repair_flush(i);
    return 1;
}
static void repair_up(void *context,const uint8_t *data,uint32_t n) {
    int i=*(int *)context;
    if (n>AXIS_OVERHEAD && n<=KL_PKT_MAX && axis_msg_type(data,n)==AXIS_MSG_DATA)
        deliver_record(i,data,n);
}
static int repair_input(int i,const uint8_t *packet,size_t n) {
    if (n<4 || memcmp(packet,"XL1",3)) return 0;
    Repair *r=repair+i;
    RepairHeader h;
    int weak;
    uint8_t tag[REPAIR_TAG];
    if (n<sizeof h+sizeof tag || n>sizeof h+KL_FRAME_MAX+sizeof tag || !has_pair(i)) return 1;
    n-=sizeof tag;
    repair_tag(i,packet,n,tag);
    if (axis_ct_compare(tag,packet+n,sizeof tag) || !repair_path(i,&weak)) return 1;
    memcpy(&h,packet,sizeof h);
    n-=sizeof h;
    char kind=(char)h.magic[3];
    if (kind!='D' && n) return 1;
    if (kind=='Q') {
        if (now<r->answer || (!r->codec && repair_memory+kl_size()>REPAIR_BUDGET)) return 1;
        r->answer=now+RETRY_MS;
        r->offered=now+PATH_CHECK_MS;
        memcpy(r->candidate,h.src,16);
        memcpy(r->offer,h.challenge,16);
        repair_send(i,'A',h.src,h.challenge,NULL,0);
        return 1;
    }
    if (memcmp(h.dst,r->local,16)) return 1;
    if (kind=='A' && now<r->asked && !memcmp(h.challenge,r->query,16)) {
        r->asked=0;
        if (repair_open(i,h.src) && repair_send(i,'C',h.src,h.challenge,NULL,0)) {
            memcpy(r->proof,h.challenge,16);
            r->ask=now+NOTICE_MS;
            r->ready=now+REPAIR_LEASE;
        }
    }
    // A lost confirmation must not strand the first burst. Each data
    // frame echoes the last completed exchange as well.
    if ((kind=='C' || kind=='D') && now<r->offered &&
        !memcmp(h.src,r->candidate,16) && !memcmp(h.challenge,r->offer,16)) {
        r->offered=0;
        if (repair_open(i,h.src)) r->ready=now+REPAIR_LEASE;
    }
    if (kind=='D' && n>=KL_HDR && r->codec && !memcmp(h.src,r->remote,16)) {
        r->drain=now+REPAIR_LEASE;
        kl_rx(r->codec,repair_clock(),packet+sizeof h,(uint32_t)n,repair_up,&i);
        repair_flush(i);
    }
    return 1;
}
