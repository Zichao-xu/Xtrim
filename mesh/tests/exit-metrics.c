// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// The real check, meter, private records and status JSON. No sockets or sleeps.
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
static int64_t clock_now = 1798678800; // on the hour
#define SCORE_TIME() clock_now
#include "exit_metrics.h"

static Policy roster = {.count=3};
static uint8_t network_id[32];
const Policy *network = &roster;
const uint8_t *digest = network_id;
int local_id;
static ExitMeter meter;
static const ExitBreak *const last = meter.history.recent;
static int sent;

_Noreturn void net_fail(const char *why) {
    fprintf(stderr, "%s\n", why);
    abort();
}

int exit_observers(Addr *out, int cap) {
    assert(cap == OBSERVERS);
    for (int i=0; i<2; i++) {
        out[i].v4.sin_family = AF_INET;
        out[i].v4.sin_addr.s_addr = htonl(0xc0000201u + i);
        out[i].v4.sin_port = htons(3478);
    }
    return 2;
}

static int send_check(Addr *a, const uint8_t *query, size_t len) {
    assert(ntohl(a->v4.sin_addr.s_addr) == 0xc0000201u + sent%2);
    assert(len == 20 && query[1] == 1);
    sent++;
    return 1;
}

static const char *render(void) {
    static char json[SCORE_JSON];
    ExitView v = meter_view(&meter);
    assert(meter_json(json,sizeof json,&v));
    return json;
}
static int shows(const char *s) { return strstr(render(),s) != NULL; }
static int64_t breaks(void) {
    ExitWindow w = meter_view(&meter).week;
    return w.outages + w.losses;
}

// The clock_now clock and the poll clock advance together, in memory only.
static void sample(int64_t ms, int local, int path, const ExitCheck *c) {
    static int64_t part;
    part += ms;
    clock_now += part/1000;
    part %= 1000;
    meter_sample(&meter,meter.tick+ms,local,path,c);
}
// Keep the verdict fresh throughout the interval.
static void interval(int local, int path, int state, int64_t ms) {
    for (int64_t left=ms; left>0; left-=1000) {
        ExitCheck c = {.state=state, .observed=meter.tick};
        sample(0,local,path,&c);
        c.observed += left<1000 ? left : 1000;
        sample(left<1000 ? left : 1000,local,path,&c);
    }
}
static void up(int64_t s) { interval(1,PATH_DIRECT,INTERNET_ONLINE,s*1000); }
static void down(int64_t s) { interval(1,PATH_DIRECT,INTERNET_OFFLINE,s*1000); }
static void lost(int64_t s) { interval(1,PATH_RECOVERING,INTERNET_UNKNOWN,s*1000); }
static void begin(const char *name) {
    clock_now = (clock_now/3600+1)*3600;
    meter_start(&meter,PATH_LEASE_MS,name);
}
static void end(void) { meter_close(&meter,meter.tick); }

// Demand one check and let both rounds expire. A peer seen only before
// the check began must not supply the evidence needed for an outage.
static void timeout_check(ExitCheck *c, int fresh) {
    int64_t start = meter.tick + NOTICE_MS;
    int before = sent;
    c->demand = 1;
    for (int i=0; i<=2; i++) {
        int64_t t = start + i*NOTICE_MS;
        exit_check(c,t,fresh ? t : start,send_check);
        sample(NOTICE_MS,1,PATH_DIRECT,c);
        assert(sent-before == (i ? 4 : 2));
    }
    assert(!c->round && c->state == (fresh ? INTERNET_OFFLINE : INTERNET_UNKNOWN));
}

static void verdicts(void) {
    begin("verdicts");
    assert(shows("\"schema\":3,") && shows("\"score\":null") && !shows("version"));
    ExitCheck c = {0};
    timeout_check(&c,0);
    assert(!breaks() && !last->state);
    timeout_check(&c,1);
    assert(last->state == B_OPEN && last->cause == CAUSE_OFFLINE && breaks() == 1);
    timeout_check(&c,1);
    assert(breaks() == 1); // Repeated failure is one break.
    // The verdict expires. Nothing proves that the exit works again.
    sample(PATH_LEASE_MS+NOTICE_MS,1,PATH_DIRECT,&c);
    assert(meter.kind == M_UNKNOWN && last->state == B_OPEN && (last->cause & CAUSE_GAP) == 0);
    lost(2);
    assert(breaks() == 1 && last->cause == (CAUSE_OFFLINE|CAUSE_LOST));
    exit_success(&c,meter.tick+1);
    sample(1,1,PATH_RELAY,&c);
    assert(last->state == B_RECOVERED && breaks() == 1);
    int64_t ms = last->ms;
    up(10);
    assert(last->ms == ms);
    interval(1,PATH_RELAY,INTERNET_ONLINE,1000);
    lost(1);
    assert(breaks() == 2 && last->relay && last->cause == CAUSE_LOST && !last[1].relay);
    end();

    // A still-fresh negative result is inapplicable after losing the path.
    begin("stale");
    c = (ExitCheck){.state=INTERNET_OFFLINE, .observed=meter.tick};
    sample(0,0,PATH_UNKNOWN,&c);
    sample(NOTICE_MS,1,PATH_RECOVERING,&c);
    sample(NOTICE_MS,1,PATH_DIRECT,&c);
    assert(meter.kind == M_UNKNOWN && !breaks());
    end();
    puts("Exit metrics: two-round verdicts, one break per failure, expiry and recovery passed");
}

static void unusable(void) {
    // An exit that never connected has failed. It is not missing evidence.
    begin("never");
    interval(1,PATH_UNKNOWN,INTERNET_UNKNOWN,14000);
    assert(!breaks()); // Connecting takes a moment.
    interval(1,PATH_UNKNOWN,INTERNET_UNKNOWN,46000);
    assert(breaks() == 1 && last->state == B_OPEN && last->ms == 60000);
    assert(shows("\"score\":0.00") && shows("\"dayLosses\":1") && shows("\"unproven\":true"));
    assert(strchr(meter_view(&meter).timeline,'P'));
    end();

    // A day of perfect service cannot carry a broken exit past a failing grade.
    begin("broken");
    up(20*3600);
    assert(shows("\"score\":100.00") && shows("\"unproven\":false"));
    down(1);
    assert(shows("\"score\":59.00") && shows("\"dayOutages\":1"));
    up(299);
    assert(shows("\"score\":59.00")); // Back, not yet proven.
    up(2);
    assert(shows("\"unproven\":false") && !shows("\"score\":59.00"));
    ExitView v = meter_view(&meter);
    assert(window_score(v.day,0) > 95 && window_score(v.day,0) < 100);
    // No amount of idle time hides that the exit is broken now.
    interval(1,PATH_DIRECT,INTERNET_UNKNOWN,20*3600*1000);
    down(60);
    assert(!shows("\"score\":null"));
    v = meter_view(&meter);
    assert(v.unproven && v.day.other > v.day.good + v.day.bad);
    end();
    puts("Exit metrics: an unreachable or broken exit fails, also without a verdict passed");
}

static double grade(int broken_hours, int per_hour, int seconds) {
    begin("grade");
    for (int h=0; h<24; h++) {
        int n = h < broken_hours ? per_hour : 0;
        for (int i=0; i<n; i++) { up(1800/n); lost(seconds); up(1800/n-seconds); }
        if (!n) up(3600);
    }
    clock_now--; // the last second of the day, all 24 hours in view
    double x = window_score(meter_view(&meter).day,0);
    end();
    return x;
}
static void frequency(void) {
    double none = grade(0,0,0), one = grade(1,1,2), ten = grade(10,1,2), all = grade(24,1,2);
    assert(none == 100 && one > 95 && one < 96.5);
    assert(ten < 60 && ten > 55 && all == 0);
    // Two seconds or a minute: the hour was unreliable either way.
    double longer = grade(1,1,60);
    assert(one-longer < 1 && longer < one + .01);

    // Recorded on an iPhone on 2026-12-31: 99 min, 7 outages, 235 lost paths,
    // 12.4 min unusable. The time-weighted rule still gave it 87.48.
    begin("phone");
    for (int i=0; i<242; i++) { up(21); i%35 ? lost(3) : down(4); }
    ExitView v = meter_view(&meter);
    assert(v.day.outages == 7 && v.day.losses == 235);
    assert(window_score(v.hour,0) == 0 && window_score(v.day,0) == 0);
    end();
    puts("Exit metrics: how often it breaks outweighs how long passed");
}

static void spans(void) {
    begin("spans");
    up(1800);
    lost(1);
    up(299);
    ExitView v = meter_view(&meter);
    // One five-minute stretch of seven is void, and the only hour so far.
    assert(window_score(v.hour,0) > 85 && window_score(v.hour,0) < 86 && !window_score(v.day,0));
    up(3600);
    v = meter_view(&meter);
    assert(window_score(v.hour,0) == 100 && !v.hour.losses && v.day.losses == 1);
    up(24*3600);
    v = meter_view(&meter);
    assert(window_score(v.day,0) == 100 && !v.day.losses && v.week.losses == 1);
    assert(window_score(v.week,0) < 100);
    // Nothing older than a week counts, also in reused cells.
    clock_now += 8*24*3600;
    v = meter_view(&meter);
    assert(!v.week.losses && !v.week.good && window_score(v.week,0) < 0);
    up(300);
    v = meter_view(&meter);
    assert(v.week.good == 300000 && window_score(v.week,0) == 100);
    end();
    puts("Exit metrics: an hour, a day and a week age out separately passed");
}

static void own_side(void) {
    begin("own");
    up(600);
    interval(0,PATH_UNKNOWN,INTERNET_UNKNOWN,30000);
    lost(5); // Reconnecting after our own network returns.
    up(10);
    ExitView v = meter_view(&meter);
    assert(!breaks() && v.day.local == 30000 && v.day.lost == 5000);
    assert(window_score(v.day,0) < 100); // Unusable time still costs its duration.
    interval(0,PATH_UNKNOWN,INTERNET_UNKNOWN,30000);
    lost(16); // No longer explained by our side.
    assert(breaks() == 1 && last->cause == CAUSE_LOST && last->ms >= PATH_LEASE_MS);
    up(400);

    // Asleep for hours. Neither good, nor broken, nor a recovery of that length.
    ExitCheck c = {.state=INTERNET_ONLINE, .observed=meter.tick};
    sample(1,1,PATH_DIRECT,&c);
    v = meter_view(&meter);
    int64_t good = v.week.good;
    clock_now += 5*3600;
    meter_sample(&meter,meter.tick+5*3600*1000,1,PATH_RECOVERING,&c);
    lost(5);
    up(1);
    v = meter_view(&meter);
    assert(breaks() == 1 && v.week.good <= good+PATH_LEASE_MS+1000 && v.week.other >= 3600000);
    lost(1);
    assert(breaks() == 2); // Watched again.
    clock_now += 3600;
    meter_sample(&meter,meter.tick+3600*1000,1,PATH_DIRECT,&c);
    up(1);
    assert(last->state == B_RECOVERED && (last->cause & CAUSE_GAP));

    // A long clock jump, a clock set back and an earlier poll.
    int64_t now_ms = meter.tick + INT64_C(4294967297);
    meter_sample(&meter,now_ms,1,PATH_DIRECT,&c);
    clock_now -= 7200;
    up(60);
    meter_sample(&meter,meter.tick-100,1,PATH_RECOVERING,&c);
    assert(meter.kind == M_UP);
    render();
    end();
    puts("Exit metrics: own network, sleep and clock changes passed");
}

static void format(void) {
    begin("format");
    up(600);
    down(2);
    up(1);
    ExitView v = meter_view(&meter);
    char json[SCORE_JSON], small[8];
    assert(strlen(v.timeline) == SCORE_MINUTES && strchr(v.timeline,'-') && strchr(v.timeline,'+'));
    assert(shows("\"open\"") == 0 && shows(",3,1,0\"}"));
    assert(!meter_json(small,sizeof small,&v));
    // The widest values still fit.
    for (int i=0;i<SCORE_HISTORY;i++)
        v.recent[i] = (ExitBreak){INT64_MAX,INT64_MAX,B_RECOVERED,7,1,0};
    v.week = (ExitWindow){.good=INT64_C(700000000000),.bad=INT64_C(700000000000),.lost=INT64_C(700000000000),
        .local=INT64_C(700000000000),.other=INT64_C(700000000000),.outages=9999999,.losses=9999999};
    v.day = v.hour = v.week;
    assert(meter_json(json,sizeof json,&v));
    v.timeline[0] = '"';
    assert(!meter_json(json,sizeof json,&v));
    end();
}

static void records(void) {
    clock_now = (clock_now/3600+1)*3600;
    for (int i=0; i<3; i++) memset(roster.nodes[i].admission,10+i,32);
    assert(meter_select(&meter,1,PATH_LEASE_MS));
    char file[sizeof meter.file];
    strcpy(file,meter.file);
    struct stat st;
    assert(meter.saved && !stat(file,&st) && !(st.st_mode & 077));
    down(3);
    meter_select(&meter,-1,meter.tick);
    assert(!meter.file[0] && !last->state);
    meter_select(&meter,1,PATH_LEASE_MS);
    assert(last->state == B_INTERRUPTED && last->ms == 3000 && breaks() == 1);
    down(1);
    assert(last->state == B_OPEN && last[1].state == B_INTERRUPTED && breaks() == 2);
    up(1);
    Card tmp = roster.nodes[1];
    roster.nodes[1] = roster.nodes[2];
    roster.nodes[2] = tmp;
    strcpy(roster.info[2].name,"renamed");
    assert(!meter_select(&meter,2,meter.tick) && !strcmp(meter.file,file));
    assert(meter_select(&meter,1,meter.tick) && strcmp(meter.file,file) && !breaks());
    uint8_t *scope[] = {network_id, roster.nodes[0].admission, roster.nodes[2].admission};
    for (size_t i=0; i<sizeof scope/sizeof *scope; i++) {
        (*scope[i])++;
        assert(meter_select(&meter,2,meter.tick) && strcmp(meter.file,file) && !breaks());
        (*scope[i])--;
        assert(meter_select(&meter,2,meter.tick) && !strcmp(meter.file,file) && breaks() == 2);
        // Restarting does not clear a return that has not held yet.
        assert(meter_view(&meter).unproven);
    }
    end();

    assert(!chmod(file,0644));
    errno = ENOENT; // an old errno must not make an unreadable record look absent
    meter_select(&meter,2,PATH_LEASE_MS);
    assert(!meter.saved && !breaks());
    end();
    assert(!chmod(file,0600));
    int fd = open(file,O_RDWR);
    unsigned char byte, actual;
    assert(fd >= 0 && read(fd,&byte,1) == 1);
    byte ^= 1;
    assert(pwrite(fd,&byte,1,0) == 1 && !close(fd));
    meter_select(&meter,2,PATH_LEASE_MS);
    assert(!breaks() && !meter.saved);
    up(1);
    assert(shows("\"persisted\":false"));
    end();
    fd = open(file,O_RDONLY);
    assert(fd >= 0 && read(fd,&actual,1) == 1 && actual == byte && !close(fd));
    puts("Exit metrics: restart, reordering, network and admission scope, damaged records passed");
}

int main(void) {
    char dir[] = "exit-metrics-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir)); // path-cache.sh removes the entire private test home
    verdicts();
    unusable();
    frequency();
    spans();
    own_side();
    format();
    records();
}
