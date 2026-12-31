// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Only the poll-loop owner samples final verdicts, after any TCP fallback.
// A warning, retry or observation gap never starts another incident.
#include "exit_check.h"
#include "record.h"
#include <time.h>
#include <inttypes.h>

#ifndef XTRIM_SCORE_VERSION
#ifdef VERSION
#define XTRIM_SCORE_VERSION VERSION
#else
#define XTRIM_SCORE_VERSION "dev"
#endif
#endif
enum {
    SCORE_MINUTE = 60, SCORE_FIVE = 5 * SCORE_MINUTE,
    SCORE_MIN_MS = SCORE_MINUTE * 1000, SCORE_JSON = 4096
};
#ifndef XTRIM_SCORE_HISTORY
#define XTRIM_SCORE_HISTORY 8
#endif

enum MetricState { M_UNKNOWN, M_UP, M_DOWN, M_LOCAL, M_PEER, M_CHECK };
enum IncidentState { I_NONE, I_ACTIVE, I_INTERRUPTED, I_RECOVERED, I_RECONNECTED,
                     I_LEGACY, I_GAPPED, I_GAP_OPEN };
typedef struct {
    int64_t at, ms, failures, elapsed;
    int state, relapse, relay;
} ExitIncident;
typedef struct {
    int64_t since, online, offline, unknown, local, peer, checking;
    int64_t incidents, recoveries, interrupted, relapse, recovered_ms, longest;
    int64_t local_count, peer_count, failures, legacy_recoveries, gapped;
    ExitIncident recent[XTRIM_SCORE_HISTORY];
} ExitTotals;
typedef struct {
    int64_t schema;
    ExitTotals totals;
} ExitHistory;

// Only state changes are needed for exact 60 s / 300 s cuts, including
// multiple searches in the same second. Keep one predecessor at the cut.
typedef struct ExitStep {
    struct ExitStep *next;
    int64_t at;
    int kind, outage, search;
} ExitStep;
typedef struct {
    int64_t good, bad, peer, local, other, starts, searches;
} ExitWindow;
typedef struct {
    ExitTotals totals;
    ExitWindow minute, five;
    int64_t age, state_ms;
    int kind, saved;
    char timeline[SCORE_MINUTE+1];
} ExitView;
typedef struct {
    ExitHistory history;
    ExitStep *first, *last;
    int64_t tick, valid_until, confirmed, changed, save_at, restored, invalid_before;
    int kind, saved, dirty, corrupt;
    char file[sizeof "exit-score-" + 64];
} ExitMeter;

static inline int incident_open(const ExitTotals *t) {
    int state = t->recent[0].state;
    return state == I_ACTIVE || state == I_INTERRUPTED || state == I_GAP_OPEN;
}

static inline void meter_trim(ExitMeter *m, int64_t cutoff) {
    while (m->first && (cutoff==INT64_MAX || (m->first->next && m->first->next->at<=cutoff))) {
        ExitStep *old=m->first;
        m->first=old->next;
        free(old);
    }
    if (!m->first) m->last=NULL;
}
static inline void meter_step(ExitMeter *m, int64_t at, int kind, int outage, int search) {
    ExitStep *s=m->last;
    if (s && s->kind==kind && !outage && !search) return;
    if (!s || s->at!=at) {
        s=calloc(1,sizeof *s);
        if (!s) {
            // Losing recent detail must not stop the tunnel or falsify totals.
            meter_trim(m,INT64_MAX);
            return;
        }
        s->at=at;
        if (m->last) m->last->next=s;
        else m->first=s;
        m->last=s;
    }
    s->kind=kind;
    s->outage+=outage;
    s->search+=search;
}
static inline void meter_elapsed(ExitMeter *m, int64_t ts) {
    if (ts<=m->tick) return;
    ExitTotals *t=&m->history.totals;
    int64_t end=ts<m->valid_until ? ts : m->valid_until;
    if (end<m->tick) end=m->tick;
    int64_t ms=end-m->tick, gap=ts-end;
    if (gap) meter_step(m,end,M_UNKNOWN,0,0);
    meter_trim(m,ts-SCORE_FIVE*1000);
    t->unknown+=gap;
    if (m->kind==M_UP) t->online+=ms;
    else if (m->kind==M_DOWN) {
        t->offline+=ms;
        t->recent[0].ms+=ms;
        if (t->recent[0].ms>t->longest) t->longest=t->recent[0].ms;
    } else if (m->kind==M_LOCAL) t->local+=ms;
    else if (m->kind==M_PEER) t->peer+=ms;
    else if (m->kind==M_CHECK) t->checking+=ms;
    else t->unknown+=ms;
    ExitIncident *e=&t->recent[0];
    if (e->state==I_ACTIVE || e->state==I_GAP_OPEN) {
        e->elapsed+=ts-m->tick;
        if (gap || m->kind!=M_DOWN) e->state=I_GAP_OPEN;
    }
    m->tick=ts;
    m->dirty=1;
}

static inline void meter_save(ExitMeter *m, int force) {
    if (!m->file[0] || !m->dirty || m->corrupt || (!force && m->tick<m->save_at)) return;
    struct { uint8_t sum[32]; ExitHistory history; } record={.history=m->history};
    axis_sha3(record.sum,(uint8_t *)&record.history,sizeof record.history);
    m->saved=record_write(m->file,&record,sizeof record,0);
    m->dirty=!m->saved;
    m->save_at=m->tick+PATH_LEASE_MS;
}
static inline void meter_close(ExitMeter *m, int64_t ts) {
    if (!m->file[0]) return;
    meter_elapsed(m,ts);
    meter_save(m,1);
    meter_trim(m,INT64_MAX);
    *m=(ExitMeter){0};
}

// Read the unversioned local v68 record once. Its recovery clock omitted
// gaps, so preserve the history without certifying those recovery times.
typedef struct {
    int64_t since, online, offline, unknown, local, peer, checking;
    int64_t incidents, recoveries, interrupted, relapse, recovered_ms, longest, last;
    int64_t local_count, peer_count, observations, failures;
    struct { int64_t at, ms, failures; int state, relapse, relay; } recent[8];
    uint16_t bins[301][6];
} ExitV1;

static inline int meter_read(ExitHistory *history, int fd) {
    union { ExitV1 old; ExitHistory current; } data;
    uint8_t sum[32], expected[32], extra;
    if (read(fd,expected,sizeof expected)!=sizeof expected) return 0;
    ssize_t n=read(fd,&data,sizeof data);
    if ((n!=sizeof data.old && n!=sizeof data.current) || read(fd,&extra,1)!=0) return 0;
    axis_sha3(sum,(uint8_t *)&data,n);
    if (memcmp(sum,expected,sizeof sum)) return 0;
    if (n==sizeof data.current) {
        if (data.current.schema!=2) return 0;
        *history=data.current;
        return 1;
    }
    const ExitV1 *p=&data.old;
    ExitTotals *t=&history->totals;
    *t=(ExitTotals){
        .since=p->since, .online=p->online, .offline=p->offline, .unknown=p->unknown,
        .local=p->local, .peer=p->peer, .checking=p->checking, .incidents=p->incidents,
        .legacy_recoveries=p->recoveries, .interrupted=p->interrupted, .relapse=p->relapse,
        .longest=p->longest, .local_count=p->local_count, .peer_count=p->peer_count,
        .failures=p->failures
    };
    for (int i=0;i<8 && i<XTRIM_SCORE_HISTORY && p->recent[i].state;i++) {
        int state=p->recent[i].state;
        t->recent[i]=(ExitIncident){p->recent[i].at,p->recent[i].ms,p->recent[i].failures,-1,
            state==I_RECOVERED ? I_LEGACY : state,p->recent[i].relapse,p->recent[i].relay};
    }
    return 1;
}

static inline void meter_start(ExitMeter *m, int64_t ts, const char *file) {
    *m=(ExitMeter){.history.schema=2,.tick=ts,.changed=ts,.kind=M_UNKNOWN};
    meter_step(m,ts,M_UNKNOWN,0,0);
    snprintf(m->file,sizeof m->file,"%s",file);
    errno=0; // a rejected private record is not a missing record
    int fd=record_input(m->file,1,0);
    if (fd>=0) {
        m->corrupt=!meter_read(&m->history,fd);
        close(fd);
    } else if (errno!=ENOENT) m->corrupt=1;
    ExitTotals *t=&m->history.totals;
    if (!t->since) t->since=time(NULL);
    if (incident_open(t) && t->recent[0].state!=I_INTERRUPTED) {
        t->recent[0].state=I_INTERRUPTED;
        t->recent[0].elapsed=-1;
        t->interrupted++;
    }
    m->dirty=1;
    meter_save(m,1);
}
static inline int meter_select(ExitMeter *m, int target, int64_t ts) {
    char file[sizeof m->file] = "exit-score-";
    if (target < 0) { meter_close(m,ts); return 0; }
    // Reordered and renamed members keep their history. Re-admission,
    // reusing a private IP or changing the program version cannot inherit it.
    uint8_t id[32], scope[3*32 + sizeof(XTRIM_SCORE_VERSION)];
    memcpy(scope,digest,32);
    memcpy(scope+32,network->nodes[local_id].admission,32);
    memcpy(scope+64,network->nodes[target].admission,32);
    memcpy(scope+96,XTRIM_SCORE_VERSION,sizeof(XTRIM_SCORE_VERSION));
    axis_sha3(id,scope,sizeof scope);
    hex(file+strlen(file),id,32);
    if (!strcmp(m->file,file)) return 0;
    meter_close(m,ts);
    meter_start(m,ts,file);
    return 1;
}

static inline void meter_sample(ExitMeter *m, int64_t ts, int local, int path, const ExitCheck *check) {
    if (!m->file[0] || ts<m->tick) return;
    meter_elapsed(m,ts);
    ExitTotals *t=&m->history.totals;
    int reachable=path==PATH_DIRECT || path==PATH_RELAY;
    if (!local || !reachable) m->invalid_before=ts;
    int fresh=check->observed>m->invalid_before && ts>=check->observed &&
              ts-check->observed<PATH_LEASE_MS;
    int kind=!local ? M_LOCAL : !reachable ? (local<0 ? M_UNKNOWN : M_PEER) :
             check->state==INTERNET_CHECKING ? M_CHECK :
             !fresh ? M_UNKNOWN : check->state==INTERNET_ONLINE ? M_UP :
             check->state==INTERNET_OFFLINE ? M_DOWN : M_UNKNOWN;
    int verdict=kind==M_UP || kind==M_DOWN;
    m->valid_until=(verdict ? check->observed : ts)+PATH_LEASE_MS;
    int search=kind==M_PEER && m->kind!=M_PEER;
    if (kind!=m->kind) {
        if (kind==M_LOCAL) t->local_count++;
        if (search) t->peer_count++;
        m->kind=kind;
        m->changed=ts;
        m->dirty=1;
    }
    int observed=verdict && m->confirmed!=check->observed;
    if (observed) m->confirmed=check->observed;
    int save=0;
    int outage=kind==M_DOWN && !incident_open(t);
    meter_step(m,ts,kind,outage,search);
    if (outage) {
        int repeat=m->restored && ts-m->restored<=SCORE_MINUTE*1000;
        memmove(t->recent+1,t->recent,sizeof t->recent-sizeof t->recent[0]);
        t->recent[0]=(ExitIncident){.at=time(NULL),.state=I_ACTIVE,.relapse=repeat,
                                    .relay=path==PATH_RELAY};
        t->incidents++;
        t->relapse+=repeat;
        save=1;
    } else if (kind==M_UP && incident_open(t)) {
        ExitIncident *e=&t->recent[0];
        if (e->state==I_ACTIVE) {
            t->recoveries++;
            t->recovered_ms+=e->elapsed;
            e->state=I_RECOVERED;
        } else if (e->state==I_GAP_OPEN) {
            e->state=I_GAPPED;
            t->gapped++;
        } else e->state=I_RECONNECTED;
        m->restored=ts;
        save=1;
    } else if (!verdict && t->recent[0].state==I_ACTIVE) {
        t->recent[0].state=I_GAP_OPEN;
        save=1;
    }
    if (observed && kind==M_DOWN) {
        t->failures++;
        t->recent[0].failures++;
    }
    if (save) m->dirty=1;
    meter_save(m,save);
}

// Clip each interval to the window. Counts are attached to the instant a
// transition began, independent of how much of its duration remains visible.
static inline ExitWindow meter_window(const ExitMeter *m, int seconds) {
    ExitWindow w={0};
    int64_t cutoff=m->tick-seconds*1000;
    for (const ExitStep *s=m->first;s;s=s->next) {
        int64_t end=s->next ? s->next->at : m->tick;
        if (end<cutoff) continue;
        int64_t ms=end-(s->at<cutoff ? cutoff : s->at);
        if (s->kind==M_UP) w.good+=ms;
        else if (s->kind==M_DOWN) w.bad+=ms;
        else if (s->kind==M_PEER) w.peer+=ms;
        else if (s->kind==M_LOCAL) w.local+=ms;
        else w.other+=ms;
        if (s->at>=cutoff) {
            w.starts+=s->outage;
            w.searches+=s->search;
        }
    }
    return w;
}
static inline ExitView meter_view(const ExitMeter *m) {
    ExitView v={.totals=m->history.totals,.kind=m->kind,.saved=m->saved,
                .state_ms=m->tick-m->changed,.age=m->confirmed ? m->tick-m->confirmed : -1};
    v.minute=meter_window(m,SCORE_MINUTE);
    v.five=meter_window(m,SCORE_FIVE);
    const ExitStep *s=m->first;
    for (int j=SCORE_MINUTE-1,n=0;s && j>=0;j--) {
        int64_t at=m->tick-j*1000;
        if (s->at>at) continue;
        while (s->next && s->next->at<=at) s=s->next;
        v.timeline[n++]="?+-LP~"[s->kind];
    }
    return v;
}

// Decimal JSON independent of the host's numeric locale. No observation
// produces null, never a perfect score or an invented zero failure rate.
static inline char *metric_number(char out[32], double x) {
    if (x < 0) { strcpy(out,"null"); return out; }
    uint64_t n = (uint64_t)(x * 100 + .5);
    snprintf(out,32,"%" PRIu64 ".%02u",n/100,(unsigned)(n%100));
    return out;
}
static inline double metric_ratio(double a, double b) { return b>0 ? 100*a/b : -1; }
static inline int window_json(char *buf, size_t cap, const char *name, ExitWindow w) {
    int n=snprintf(buf,cap,
        "\"%sMs\":%" PRId64 ",\"%sOnlineMs\":%" PRId64 ",\"%sOfflineMs\":%" PRId64
        ",\"%sSearchMs\":%" PRId64 ",\"%sLocalMs\":%" PRId64 ",\"%sOtherMs\":%" PRId64
        ",\"%sOutages\":%" PRId64 ",\"%sSearches\":%" PRId64,
        name,w.good+w.bad+w.peer+w.local+w.other,name,w.good,name,w.bad,
        name,w.peer,name,w.local,name,w.other,name,w.starts,name,w.searches);
    return n>0 && (size_t)n<cap;
}

static inline int meter_json(char *out, size_t cap, const ExitView *v) {
    const ExitTotals *t=&v->totals;
    if (!t->since || v->kind<M_UNKNOWN || v->kind>M_CHECK) return 0;
    // No packet weighting or time-window penalties. A second of searching
    // counts against path stability, never as a confirmed internet outage.
    int64_t valid=t->online+t->offline, assessed=valid+t->peer;
    int64_t uncertain=t->unknown+t->checking, all=assessed+uncertain+t->local;
    int ready=valid>0 && assessed>=SCORE_MIN_MS && assessed>uncertain;
    double score=ready ? metric_ratio(t->online,assessed) : -1;
    // Never round away an actual loss and show a perfect grade.
    if ((t->offline || t->peer) && score>99.99) score=99.99;
    char values[6][32], minute[384], five[384];
    if (!window_json(minute,sizeof minute,"minute",v->minute) ||
        !window_json(five,sizeof five,"five",v->five)) return 0;
    const char *states[]={"unknown","online","offline","no-uplink","searching","checking"};
    char strip[sizeof v->timeline];
    memcpy(strip,v->timeline,sizeof strip);
    strip[sizeof strip-1]=0;
    if (strspn(strip,"?+-LP~")!=strlen(strip)) return 0;
    // Keep both confirmed time and elapsed time until first observed success.
    char events[sizeof(t->recent)*4+1]={0};
    size_t used=0;
    for (int j=0;j<XTRIM_SCORE_HISTORY && t->recent[j].state;j++) {
        const ExitIncident *e=t->recent+j;
        int n=snprintf(events+used,sizeof events-used,"%s%" PRId64 ",%" PRId64
                       ",%d,%d,%d,%" PRId64 ",%" PRId64,
                       used ? "|" : "", e->at,e->ms,e->state,e->relapse,e->relay,e->failures,e->elapsed);
        if (n<0 || (size_t)n>=sizeof events-used) return 0;
        used+=n;
    }
    int n=snprintf(out,cap,
        "{\"schema\":2,\"version\":\"%s\",\"since\":%" PRId64 ",\"observation\":\"%s\",\"stateMs\":%" PRId64
        ",\"incidents\":%" PRId64 ",\"recoveries\":%" PRId64 ",\"interrupted\":%" PRId64
        ",\"gapped\":%" PRId64 ",\"legacyRecoveries\":%" PRId64 ",\"relapses\":%" PRId64
        ",\"onlineMs\":%" PRId64 ",\"offlineMs\":%" PRId64 ",\"unknownMs\":%" PRId64 ",\"checkingMs\":%" PRId64
        ",\"localDownMs\":%" PRId64 ",\"unreachableMs\":%" PRId64 ",\"localDrops\":%" PRId64 ",\"peerDrops\":%" PRId64
        ",\"failures\":%" PRId64 ",\"currentMs\":%" PRId64 ",\"longestMs\":%" PRId64
        ",\"recoveredMs\":%" PRId64 ",\"ageMs\":%" PRId64 ",\"open\":%s,\"persisted\":%s"
        ",\"assessedMs\":%" PRId64 ",\"monitoredMs\":%" PRId64 ",\"score\":%s,\"downLoss\":%s,\"searchLoss\":%s"
        ",\"availability\":%s,\"coverage\":%s,\"scoreCoverage\":%s,\"minMs\":%d,\"leaseMs\":%d"
        ",%s,%s,\"timeline\":\"%s\",\"recent\":\"%s\"}",
        XTRIM_SCORE_VERSION,t->since,states[v->kind],v->state_ms,
        t->incidents,t->recoveries,t->interrupted,t->gapped,t->legacy_recoveries,t->relapse,
        t->online,t->offline,t->unknown,t->checking,t->local,t->peer,t->local_count,t->peer_count,
        t->failures,incident_open(t) ? t->recent[0].ms : 0,t->longest,t->recovered_ms,v->age,
        incident_open(t) ? "true" : "false",v->saved ? "true" : "false",
        assessed,all,metric_number(values[0],score),
        metric_number(values[1],ready ? metric_ratio(t->offline,assessed) : -1),
        metric_number(values[2],ready ? metric_ratio(t->peer,assessed) : -1),
        metric_number(values[3],metric_ratio(t->online,valid)),
        metric_number(values[4],metric_ratio(valid,all)),
        metric_number(values[5],metric_ratio(assessed,all)),
        SCORE_MIN_MS,PATH_LEASE_MS,minute,five,strip,events);
    return n>0 && (size_t)n<cap;
}
