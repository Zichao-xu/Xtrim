// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// How far the selected exit can be relied on. One rule over three spans: a
// stretch in which the exit broke has no good time at all. The last hour is cut
// into five-minute stretches, the last day and week into hours. How often it
// breaks therefore weighs more than how long, without invented weights.
// Only the poll-loop owner samples final verdicts, after any TCP fallback.
#include "exit_check.h"
#include "record.h"
#include <time.h>
#include <inttypes.h>

enum {
    SCORE_MINUTES = 60, SCORE_DAY = 24, SCORE_HOURS = 7 * SCORE_DAY,
    SCORE_STRETCH = 5,      // minutes: one stretch of the last hour, and how long a return must hold
    SCORE_FAIL = 59,        // the most an exit can have while it is broken or has just returned
    SCORE_SAVE_MS = 60000,  // breaks are saved at once
    SCORE_HISTORY = 8, SCORE_JSON = 4096
};
#ifndef SCORE_TIME
#define SCORE_TIME() ((int64_t)time(NULL))
#endif

enum MetricState { M_UNKNOWN, M_UP, M_DOWN, M_LOCAL, M_PEER, M_CHECK };
enum BreakState { B_NONE, B_OPEN, B_INTERRUPTED, B_RECOVERED };
enum { CAUSE_OFFLINE = 1, CAUSE_LOST = 2, CAUSE_GAP = 4 }; // CAUSE_GAP: not observed throughout
typedef struct {
    int64_t at, ms; // wall-clock start, time until the exit worked again or now
    int32_t state, cause, relay, pad;
} ExitBreak;
// One minute or one hour of wall-clock time.
typedef struct {
    int32_t at;
    uint32_t good, bad, lost, local, other;
    uint16_t outages, losses, broken, pad;
} ExitCell;
typedef struct {
    ExitCell minutes[SCORE_MINUTES], hours[SCORE_HOURS];
    ExitBreak recent[SCORE_HISTORY];
} ExitHistory;
typedef struct {
    int64_t clean, good, bad, lost, local, other, outages, losses;
} ExitWindow;
typedef struct {
    ExitWindow hour, day, week;
    ExitBreak recent[SCORE_HISTORY];
    int64_t state_ms;
    int kind, saved, unproven;
    char timeline[SCORE_MINUTES+1];
} ExitView;
typedef struct {
    ExitHistory history;
    int64_t tick, valid_until, changed, save_at, invalid_before;
    int kind, linked, relay, saved, dirty, corrupt;
    char file[sizeof "exit-score-" + 64];
} ExitMeter;

static inline ExitCell *meter_cell(ExitCell *cells, int n, int64_t at) {
    ExitCell *c = cells + at % n;
    if (c->at != at) *c = (ExitCell){.at=(int32_t)at};
    return c;
}
static inline int meter_broken(const ExitMeter *m) { return m->history.recent[0].state == B_OPEN; }

static inline void meter_elapsed(ExitMeter *m, int64_t ts) {
    if (ts <= m->tick) return;
    int64_t end = ts < m->valid_until ? ts : m->valid_until, wall = SCORE_TIME();
    if (end < m->tick) end = m->tick;
    int64_t ms = end - m->tick, gap = ts - end, hour = 3600000;
    ExitCell *cells[] = {meter_cell(m->history.minutes,SCORE_MINUTES,wall/60),
                         meter_cell(m->history.hours,SCORE_HOURS,wall/3600)};
    for (int i=0; i<2; i++) {
        ExitCell *c = cells[i];
        uint32_t *to = m->kind==M_UP ? &c->good : m->kind==M_DOWN ? &c->bad :
                       m->kind==M_PEER ? &c->lost : m->kind==M_LOCAL ? &c->local : &c->other;
        *to += ms;
        // A sleeping device observes nothing. Keep that out of the grade.
        c->other += gap < hour ? gap : hour;
        if (meter_broken(m) && (m->kind==M_DOWN || m->kind==M_PEER)) c->broken = 1;
    }
    if (meter_broken(m)) {
        m->history.recent[0].ms += ts - m->tick;
        if (gap >= PATH_LEASE_MS) m->history.recent[0].cause |= CAUSE_GAP;
    }
    m->tick = ts;
    m->dirty = 1;
}

static inline void meter_save(ExitMeter *m, int force) {
    if (!m->file[0] || !m->dirty || m->corrupt || (!force && m->tick<m->save_at)) return;
    static struct { uint8_t sum[32]; ExitHistory history; } record;
    record.history = m->history;
    axis_sha3(record.sum,(uint8_t *)&record.history,sizeof record.history);
    m->saved = record_write(m->file,&record,sizeof record,0);
    m->dirty = !m->saved;
    m->save_at = m->tick + SCORE_SAVE_MS;
}
static inline void meter_close(ExitMeter *m, int64_t ts) {
    if (!m->file[0]) return;
    meter_elapsed(m,ts);
    meter_save(m,1);
    memset(m,0,sizeof *m);
}
static inline int meter_read(ExitHistory *history, int fd) {
    uint8_t sum[32], expected[32], extra;
    if (read(fd,expected,sizeof expected) != sizeof expected ||
        read(fd,history,sizeof *history) != sizeof *history || read(fd,&extra,1) != 0) return 0;
    axis_sha3(sum,(uint8_t *)history,sizeof *history);
    return !memcmp(sum,expected,sizeof sum);
}
static inline void meter_start(ExitMeter *m, int64_t ts, const char *file) {
    memset(m,0,sizeof *m);
    m->tick = m->changed = ts;
    snprintf(m->file,sizeof m->file,"%s",file);
    errno = 0; // a rejected private record is not a missing record
    int fd = record_input(m->file,1,0);
    if (fd >= 0) {
        m->corrupt = !meter_read(&m->history,fd);
        close(fd);
        if (m->corrupt) memset(&m->history,0,sizeof m->history);
    } else if (errno != ENOENT) m->corrupt = 1;
    if (meter_broken(m)) m->history.recent[0].state = B_INTERRUPTED;
    m->dirty = 1;
    meter_save(m,1);
}
static inline int meter_select(ExitMeter *m, int target, int64_t ts) {
    char file[sizeof m->file] = "exit-score-";
    if (target < 0) { meter_close(m,ts); return 0; }
    // Reordered and renamed members keep their history, and so does an updated
    // program. Re-admission, reusing a private IP or another rule cannot inherit it.
    static const char rule[] = "AXIS exit score 3";
    uint8_t id[32], scope[3*32 + sizeof rule];
    memcpy(scope,digest,32);
    memcpy(scope+32,network->nodes[local_id].admission,32);
    memcpy(scope+64,network->nodes[target].admission,32);
    memcpy(scope+96,rule,sizeof rule);
    axis_sha3(id,scope,sizeof scope);
    hex(file+strlen(file),id,32);
    if (!strcmp(m->file,file)) return 0;
    meter_close(m,ts);
    meter_start(m,ts,file);
    return 1;
}

static inline void meter_sample(ExitMeter *m, int64_t ts, int local, int path, const ExitCheck *check) {
    if (!m->file[0] || ts<m->tick) return;
    // Reconnecting after a start, after losing our own network or after sleep takes
    // a moment. It breaks nothing unless it outlasts a path lease.
    if (ts - m->tick >= PATH_LEASE_MS || !local) m->linked = 0;
    meter_elapsed(m,ts);
    int reachable=path==PATH_DIRECT || path==PATH_RELAY;
    if (!local || !reachable) m->invalid_before=ts;
    if (reachable) m->relay=path==PATH_RELAY; // a lost exit is listed with its last path
    int fresh=check->observed>m->invalid_before && ts>=check->observed &&
              ts-check->observed<PATH_LEASE_MS;
    int kind=!local ? M_LOCAL : !reachable ? (local<0 ? M_UNKNOWN : M_PEER) :
             check->state==INTERNET_CHECKING ? M_CHECK :
             !fresh ? M_UNKNOWN : check->state==INTERNET_ONLINE ? M_UP :
             check->state==INTERNET_OFFLINE ? M_DOWN : M_UNKNOWN;
    int verdict=kind==M_UP || kind==M_DOWN, save=0;
    m->valid_until=(verdict ? check->observed : ts)+PATH_LEASE_MS;
    if (kind!=m->kind) {
        m->kind=kind;
        m->changed=ts;
        m->dirty=1;
    }
    ExitBreak *b=m->history.recent;
    if (kind==M_UP) {
        m->linked=1;
        if (meter_broken(m)) { b->state=B_RECOVERED; save=1; }
    } else if (kind==M_DOWN || (kind==M_PEER &&
               (m->linked || meter_broken(m) || ts-m->changed>=PATH_LEASE_MS))) {
        if (!meter_broken(m)) {
            int64_t wall=SCORE_TIME(), before=ts-m->changed;
            memmove(b+1,b,sizeof m->history.recent-sizeof *b);
            *b=(ExitBreak){.at=wall-before/1000,.ms=before,.state=B_OPEN,.relay=m->relay};
            ExitCell *cells[]={meter_cell(m->history.minutes,SCORE_MINUTES,wall/60),
                               meter_cell(m->history.hours,SCORE_HOURS,wall/3600)};
            for (int i=0;i<2;i++) {
                cells[i]->broken=1;
                if (kind==M_DOWN) cells[i]->outages++;
                else cells[i]->losses++;
            }
            save=1;
        }
        b->cause|=kind==M_DOWN ? CAUSE_OFFLINE : CAUSE_LOST;
    }
    if (save) m->dirty=1;
    meter_save(m,save);
}

// The last n cells up to now, in stretches that each count whole or not at all.
static inline ExitWindow meter_window(const ExitCell *cells, int size, int64_t now, int n, int stretch) {
    ExitWindow w={0};
    int64_t good=0;
    int broken=0;
    for (int64_t at=now-n+1; at<=now; at++) {
        const ExitCell *c=cells+at%size;
        if (c->at==at) {
            good+=c->good;
            broken|=c->broken;
            w.good+=c->good; w.bad+=c->bad; w.lost+=c->lost; w.local+=c->local; w.other+=c->other;
            w.outages+=c->outages; w.losses+=c->losses;
        }
        if (at==now || (at+1)%stretch==0) {
            if (!broken) w.clean+=good;
            good=broken=0;
        }
    }
    return w;
}
static inline ExitView meter_view(const ExitMeter *m) {
    const ExitHistory *h=&m->history;
    const ExitBreak *b=h->recent;
    int64_t wall=SCORE_TIME(), minute=wall/60;
    ExitView v={.kind=m->kind,.saved=m->saved,.state_ms=m->tick-m->changed};
    memcpy(v.recent,h->recent,sizeof v.recent);
    v.hour=meter_window(h->minutes,SCORE_MINUTES,minute,SCORE_MINUTES,SCORE_STRETCH);
    v.day=meter_window(h->hours,SCORE_HOURS,wall/3600,SCORE_DAY,1);
    v.week=meter_window(h->hours,SCORE_HOURS,wall/3600,SCORE_HOURS,1);
    v.unproven=b->state==B_OPEN ||
        (b->state==B_RECOVERED && wall-b->at-b->ms/1000 < SCORE_STRETCH*60);
    for (int i=0;i<SCORE_MINUTES;i++) {
        int64_t at=minute-SCORE_MINUTES+1+i;
        const ExitCell *c=h->minutes+at%SCORE_MINUTES;
        v.timeline[i]=c->at!=at ? '?' : c->broken ? (c->bad>c->lost || c->outages>c->losses ? '-' : 'P') :
                      c->good ? '+' : c->local ? 'L' : '?';
    }
    return v;
}

// Decimal JSON independent of the host's numeric locale. No observation
// produces null, never a perfect score. Five minutes make a grade, and
// a broken exit needs only one: it has failed, it does not lack data.
static inline double window_score(ExitWindow w, int unproven) {
    int64_t scored=w.good+w.bad+w.lost;
    if (scored < (unproven ? 1 : SCORE_STRETCH)*60000) return -1;
    double score=100.0*w.clean/scored;
    // Never round away an actual loss and show a perfect grade.
    return w.clean<scored && score>99.99 ? 99.99 : score;
}
static inline char *metric_number(char out[32], double x) {
    if (x < 0) { strcpy(out,"null"); return out; }
    uint64_t n = (uint64_t)(x * 100 + .5);
    snprintf(out,32,"%" PRIu64 ".%02u",n/100,(unsigned)(n%100));
    return out;
}
static inline int window_json(char *buf, size_t cap, const char *name, ExitWindow w, int unproven) {
    char score[32];
    int n=snprintf(buf,cap,
        "\"%sScore\":%s,\"%sOnlineMs\":%" PRId64 ",\"%sOfflineMs\":%" PRId64
        ",\"%sLostMs\":%" PRId64 ",\"%sLocalMs\":%" PRId64 ",\"%sOtherMs\":%" PRId64
        ",\"%sOutages\":%" PRId64 ",\"%sLosses\":%" PRId64,
        name,metric_number(score,window_score(w,unproven)),name,w.good,name,w.bad,
        name,w.lost,name,w.local,name,w.other,name,w.outages,name,w.losses);
    return n>0 && (size_t)n<cap;
}
static inline int meter_json(char *out, size_t cap, const ExitView *v) {
    // Another program version may have published this view.
    if (v->kind<M_UNKNOWN || v->kind>M_CHECK || v->timeline[SCORE_MINUTES] ||
        strspn(v->timeline,"?+-LP")!=SCORE_MINUTES) return 0;
    double score=window_score(v->day,v->unproven);
    if (v->unproven && score>SCORE_FAIL) score=SCORE_FAIL;
    char value[32], hour[384], day[384], week[384], recent[sizeof(v->recent)*2+1]={0};
    if (!window_json(hour,sizeof hour,"hour",v->hour,v->unproven) ||
        !window_json(day,sizeof day,"day",v->day,v->unproven) ||
        !window_json(week,sizeof week,"week",v->week,v->unproven)) return 0;
    size_t used=0;
    for (int j=0;j<SCORE_HISTORY && v->recent[j].state;j++) {
        const ExitBreak *b=v->recent+j;
        int n=snprintf(recent+used,sizeof recent-used,"%s%" PRId64 ",%" PRId64 ",%d,%d,%d",
                       used ? "|" : "",b->at,b->ms,b->state,b->cause,b->relay);
        if (n<0 || (size_t)n>=sizeof recent-used) return 0;
        used+=n;
    }
    const char *states[]={"unknown","online","offline","no-uplink","searching","checking"};
    int n=snprintf(out,cap,
        "{\"schema\":3,\"observation\":\"%s\",\"stateMs\":%" PRId64 ",\"score\":%s"
        ",\"unproven\":%s,\"persisted\":%s,%s,%s,%s,\"timeline\":\"%s\",\"recent\":\"%s\"}",
        states[v->kind],v->state_ms,metric_number(value,score),
        v->unproven ? "true" : "false",v->saved ? "true" : "false",hour,day,week,v->timeline,recent);
    return n>0 && (size_t)n<cap;
}
