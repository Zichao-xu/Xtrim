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
    SCORE_BINS = SCORE_FIVE + 1, // room for both partial end seconds
    SCORE_EVENT_MS = 2 * NOTICE_MS, // cost of a complete detection cycle
    SCORE_SLOW_MS = PATH_LEASE_MS,  // one full observation lease
    SCORE_JSON = 4096
};
#ifndef XTRIM_SCORE_HISTORY
#define XTRIM_SCORE_HISTORY 8
#endif
enum MetricState { M_UNKNOWN, M_UP, M_DOWN, M_LOCAL, M_PEER, M_CHECK };
enum IncidentState { I_NONE, I_ACTIVE, I_INTERRUPTED, I_RECOVERED, I_RECONNECTED };
typedef struct {
    int64_t at, ms, failures;
    int state, relapse, relay;
} ExitIncident;
typedef struct {
    int64_t since, online, offline, unknown, local, peer, checking;
    int64_t incidents, recoveries, interrupted, relapse, recovered_ms, longest, last;
    int64_t local_count, peer_count, observations, failures;
    ExitIncident recent[XTRIM_SCORE_HISTORY];
} ExitTotals;
// Per-second bins on the observed clock. Pauses never improve the grade.
typedef struct { uint16_t down, down_end, slow, starts, repeats, start_ms; } ExitBin;
typedef struct {
    ExitTotals totals;
    ExitBin bins[SCORE_BINS];
} ExitHistory;
typedef struct {
    int64_t good, bad, starts, repeats, slow, pending;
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
    int64_t tick, valid_until, confirmed, changed, save_at, restored, chart_at;
    int kind, saved, dirty, corrupt;
    char file[sizeof "exit-score-" + 64];
    char timeline[SCORE_MINUTE+1];
} ExitMeter;

static inline int incident_open(const ExitTotals *t) {
    int state = t->recent[0].state;
    return state == I_ACTIVE || state == I_INTERRUPTED;
}
static inline void meter_elapsed(ExitMeter *m, int64_t now_ms) {
    if (now_ms <= m->tick) return;
    ExitTotals *t = &m->history.totals;
    int64_t end = now_ms < m->valid_until ? now_ms : m->valid_until;
    int64_t ms = end > m->tick ? end - m->tick : 0;
    t->unknown += now_ms - m->tick - ms;
    m->tick = now_ms;
    m->dirty = 1;
    if (m->kind == M_LOCAL) t->local += ms;
    else if (m->kind == M_PEER) t->peer += ms;
    else if (m->kind == M_CHECK) t->checking += ms;
    else if (m->kind == M_UNKNOWN) t->unknown += ms;
    else while (ms > 0) {
        int64_t total = t->online + t->offline;
        int64_t step = 1000 - total % 1000;
        if (step > ms) step = ms;
        ExitBin *b = &m->history.bins[(total/1000)%SCORE_BINS];
        if (m->kind == M_UP) t->online += step;
        else {
            int64_t *length = &t->recent[0].ms;
            int64_t slow = *length + step - SCORE_SLOW_MS;
            if (slow > 0) b->slow += slow < step ? slow : step;
            *length += step;
            if (*length > t->longest) t->longest = *length;
            t->offline += step;
            b->down += step;
            b->down_end = total%1000 + step;
        }
        if ((total+step)%1000 == 0)
            m->history.bins[((total+step)/1000)%SCORE_BINS] = (ExitBin){0};
        ms -= step;
    }
}

static inline void meter_save(ExitMeter *m, int force) {
    if (!m->file[0] || !m->dirty || m->corrupt || (!force && m->tick < m->save_at)) return;
    // Read/write one small private record. No destination, packet or name.
    struct { uint8_t sum[32]; ExitHistory history; } record = {.history=m->history};
    axis_sha3(record.sum,(uint8_t *)&record.history,sizeof record.history);
    m->saved = record_write(m->file,&record,sizeof record,0);
    m->dirty = !m->saved;
    m->save_at = m->tick + PATH_LEASE_MS;
}
static inline void meter_close(ExitMeter *m, int64_t ts) {
    if (!m->file[0]) return;
    meter_elapsed(m,ts);
    meter_save(m,1);
    *m = (ExitMeter){0};
}
static inline void meter_start(ExitMeter *m, int64_t ts, const char *file) {
    *m = (ExitMeter){.tick=ts, .changed=ts, .chart_at=ts, .kind=M_UNKNOWN};
    snprintf(m->file,sizeof m->file,"%s",file);
    errno = 0; // a rejected private record is not a missing record
    int fd = record_input(m->file,1,0);
    if (fd >= 0) {
        struct { uint8_t sum[32]; ExitHistory history; } record;
        uint8_t sum[32], extra;
        int ok = read(fd,&record,sizeof record)==sizeof record && read(fd,&extra,1)==0;
        close(fd);
        if (ok) {
            axis_sha3(sum,(uint8_t *)&record.history,sizeof record.history);
            ok = !memcmp(sum,record.sum,sizeof sum);
        }
        if (ok) m->history = record.history;
        else m->corrupt = 1; // do not overwrite a damaged history
    } else if (errno != ENOENT) m->corrupt = 1;
    ExitTotals *t = &m->history.totals;
    if (!t->since) t->since = time(NULL);
    // An unobserved restart cannot count as an automatic recovery. Keep
    // the incident open until a true online verdict, even across restarts.
    if (t->recent[0].state == I_ACTIVE) {
        t->recent[0].state = I_INTERRUPTED;
        t->interrupted++;
    }
    m->dirty = 1;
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
    if (!m->file[0]) return;
    meter_elapsed(m,ts);
    ExitTotals *t = &m->history.totals;
    int reachable = path == PATH_DIRECT || path == PATH_RELAY;
    int fresh = check->observed > 0 && ts >= check->observed &&
                ts - check->observed < PATH_LEASE_MS;
    int kind = !local ? M_LOCAL : !reachable ? (local < 0 ? M_UNKNOWN : M_PEER) :
               check->state == INTERNET_CHECKING ? M_CHECK :
               !fresh ? M_UNKNOWN : check->state == INTERNET_ONLINE ? M_UP :
               check->state == INTERNET_OFFLINE ? M_DOWN : M_UNKNOWN;
    int verdict = kind == M_UP || kind == M_DOWN;
    m->valid_until = (verdict ? check->observed : ts) + PATH_LEASE_MS;
    int save = 0;
    if (kind != m->kind) {
        if (kind == M_LOCAL) t->local_count++;
        if (kind == M_PEER) t->peer_count++;
        m->kind = kind;
        m->changed = ts;
    }
    int observed = verdict && m->confirmed != check->observed;
    if (observed) {
        m->confirmed = check->observed;
        t->observations++;
        t->failures += kind == M_DOWN;
    }
    if (kind == M_DOWN && !incident_open(t)) {
        int repeat = m->restored && ts - m->restored <= SCORE_MINUTE*1000;
        memmove(t->recent+1,t->recent,sizeof t->recent - sizeof t->recent[0]);
        t->recent[0] = (ExitIncident){.at=time(NULL), .state=I_ACTIVE,
                                      .relapse=repeat, .relay=path==PATH_RELAY};
        t->incidents++;
        t->relapse += repeat;
        ExitBin *b = &m->history.bins[((t->online+t->offline)/1000)%SCORE_BINS];
        b->start_ms = (t->online+t->offline)%1000;
        b->starts++;
        b->repeats += repeat;
        save = 1;
    } else if (kind == M_UP && incident_open(t)) {
        ExitIncident *e = &t->recent[0];
        t->last = e->ms;
        if (e->state == I_ACTIVE) {
            t->recoveries++;
            t->recovered_ms += e->ms;
            e->state = I_RECOVERED;
        } else e->state = I_RECONNECTED;
        m->restored = ts;
        save = 1;
    }
    if (observed && kind == M_DOWN) t->recent[0].failures++;
    // A real-time strip including gaps. Long sleeps add no invented samples.
    int64_t slots = (ts-m->chart_at)/1000;
    if (slots >= 0 && (slots || !m->timeline[0])) {
        size_t n = strlen(m->timeline);
        size_t add = slots > SCORE_MINUTE ? SCORE_MINUTE : slots ? (size_t)slots : 1;
        size_t keep = n+add > SCORE_MINUTE ? SCORE_MINUTE-add : n;
        memmove(m->timeline,m->timeline+n-keep,keep);
        memset(m->timeline+keep,'?',add);
        m->timeline[keep+add] = 0;
        m->chart_at += slots*1000;
    }
    size_t n = strlen(m->timeline);
    if (n) m->timeline[n-1] = "?+-LP~"[kind];
    if (save) m->dirty = 1;
    if (save || (m->dirty && verdict)) meter_save(m,save);
}

static inline ExitWindow meter_window(const ExitHistory *h, int seconds) {
    const ExitTotals *t=&h->totals;
    int64_t total = t->online + t->offline;
    ExitWindow w = {0};
    for (int j=0; j<=seconds && j<=total/1000; j++) {
        const ExitBin *b = &h->bins[(total/1000-j)%SCORE_BINS];
        int skip = j==seconds ? total%1000 : 0;
        int remaining = b->down_end > skip ? b->down_end-skip : 0;
        int down = b->down < remaining ? b->down : remaining;
        w.good += (j ? 1000 : total%1000) - skip - down;
        w.bad += down;
        w.slow += b->slow < remaining ? b->slow : remaining;
        if (b->start_ms >= skip) {
            w.starts += b->starts;
            w.repeats += b->repeats;
        }
    }
    if (incident_open(t)) w.pending = w.bad < t->recent[0].ms ? w.bad : t->recent[0].ms;
    return w;
}
static inline ExitView meter_view(const ExitMeter *m) {
    ExitView v = {.totals=m->history.totals, .kind=m->kind, .saved=m->saved,
                  .state_ms=m->tick-m->changed, .age=m->confirmed ? m->tick-m->confirmed : -1};
    memcpy(v.timeline,m->timeline,sizeof v.timeline);
    v.minute=meter_window(&m->history,SCORE_MINUTE);
    v.five=meter_window(&m->history,SCORE_FIVE);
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
static inline double metric_cost(ExitWindow w) {
    return w.good+w.bad+(w.starts+w.repeats)*(double)SCORE_EVENT_MS+w.slow+w.pending;
}
static inline int meter_json(char *out, size_t cap, const ExitView *v) {
    const ExitTotals *t=&v->totals;
    if (!t->since || v->kind < M_UNKNOWN || v->kind > M_CHECK) return 0;
    ExitWindow a=v->minute, b=v->five;
    double cost=metric_cost(a), valid=(double)t->online+t->offline;
    double all=valid+t->local+t->peer+t->unknown+t->checking;
    char values[12][32];
    const char *states[]={"unknown","online","offline","no-uplink","searching","checking"};
    char strip[sizeof v->timeline];
    memcpy(strip,v->timeline,sizeof strip);
    strip[sizeof strip-1]=0;
    if (strspn(strip,"?+-LP~")!=strlen(strip)) return 0;
    // Each entry records Unix start, measured ms, outcome, recurrence,
    // relay at onset and distinct failures. Both native hosts use flat maps.
    char events[sizeof(t->recent)*4+1]={0};
    size_t used=0;
    for (int j=0; j<XTRIM_SCORE_HISTORY && t->recent[j].state; j++) {
        const ExitIncident *e=t->recent+j;
        int n=snprintf(events+used,sizeof events-used,"%s%" PRId64 ",%" PRId64 ",%d,%d,%d,%" PRId64,
                       used ? "|" : "", e->at,e->ms,e->state,e->relapse,e->relay,e->failures);
        if (n<0 || (size_t)n>=sizeof events-used) return 0;
        used+=n;
    }
    int n=snprintf(out,cap,
        "{\"version\":\"%s\",\"since\":%" PRId64 ",\"observation\":\"%s\",\"stateMs\":%" PRId64
        ",\"incidents\":%" PRId64 ",\"recoveries\":%" PRId64 ",\"interrupted\":%" PRId64 ",\"relapses\":%" PRId64
        ",\"onlineMs\":%" PRId64 ",\"offlineMs\":%" PRId64 ",\"unknownMs\":%" PRId64 ",\"checkingMs\":%" PRId64
        ",\"localDownMs\":%" PRId64 ",\"unreachableMs\":%" PRId64 ",\"localDrops\":%" PRId64 ",\"peerDrops\":%" PRId64
        ",\"observations\":%" PRId64 ",\"failures\":%" PRId64 ",\"currentMs\":%" PRId64 ",\"longestMs\":%" PRId64
        ",\"recoveredMs\":%" PRId64 ",\"lastMs\":%" PRId64 ",\"ageMs\":%" PRId64 ",\"open\":%s,\"persisted\":%s"
        ",\"score\":%s,\"score5m\":%s,\"per100h\":%s,\"availability\":%s,\"recoveryRate\":%s,\"coverage\":%s"
        ",\"downLoss\":%s,\"startLoss\":%s,\"repeatLoss\":%s,\"slowLoss\":%s,\"openLoss\":%s"
        ",\"goodMs\":%" PRId64 ",\"badMs\":%" PRId64 ",\"starts\":%" PRId64 ",\"repeats\":%" PRId64
        ",\"slowMs\":%" PRId64 ",\"pendingMs\":%" PRId64 ",\"fiveGoodMs\":%" PRId64 ",\"fiveBadMs\":%" PRId64
        ",\"fiveStarts\":%" PRId64 ",\"eventMs\":%d,\"leaseMs\":%d,\"timeline\":\"%s\",\"recent\":\"%s\"}",
        XTRIM_SCORE_VERSION,t->since,states[v->kind],v->state_ms,
        t->incidents,t->recoveries,t->interrupted,t->relapse,t->online,t->offline,t->unknown,t->checking,
        t->local,t->peer,t->local_count,t->peer_count,t->observations,t->failures,
        incident_open(t) ? t->recent[0].ms : 0,t->longest,t->recovered_ms,t->last,v->age,
        incident_open(t) ? "true" : "false",v->saved ? "true" : "false",
        metric_number(values[0],metric_ratio(a.good,cost)),
        metric_number(values[1],metric_ratio(b.good,metric_cost(b))),
        metric_number(values[2],metric_ratio(t->incidents*3600000.0,valid)),
        metric_number(values[3],metric_ratio(t->online,valid)),
        metric_number(values[4],metric_ratio(t->recoveries,t->incidents)),
        metric_number(values[5],metric_ratio(valid,all)),
        metric_number(values[6],metric_ratio(a.bad,cost)),
        metric_number(values[7],metric_ratio(a.starts*(double)SCORE_EVENT_MS,cost)),
        metric_number(values[8],metric_ratio(a.repeats*(double)SCORE_EVENT_MS,cost)),
        metric_number(values[9],metric_ratio(a.slow,cost)),
        metric_number(values[10],metric_ratio(a.pending,cost)),
        a.good,a.bad,a.starts,a.repeats,a.slow,a.pending,b.good,b.bad,b.starts,
        SCORE_EVENT_MS,SCORE_SLOW_MS,strip,events);
    return n>0 && (size_t)n<cap;
}
