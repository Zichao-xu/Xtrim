// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// The real check, meter, private records and status JSON. No sockets or sleeps.
#undef NDEBUG
#include <assert.h>
#include "exit_metrics.h"

static Policy roster = {.count=3};
static uint8_t network_id[32];
const Policy *network = &roster;
const uint8_t *digest = network_id;
int local_id;
static ExitMeter meter;
static const ExitTotals *const totals = &meter.history.totals;
static int sent;

_Noreturn void net_fail(const char *why) {
    fprintf(stderr, "%s\n", why);
    abort();
}

int exit_observers(Addr *out, int cap) {
    assert(cap == 2);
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

static void unrated(void) {
    const char *json = render();
    assert(strstr(json,"\"score\":null") && strstr(json,"\"downLoss\":null") &&
           strstr(json,"\"searchLoss\":null"));
}

// Demand one check and let both rounds expire. A peer seen only before
// the check began must not supply the evidence needed for an outage.
static void timeout_check(ExitCheck *c, int fresh) {
    int64_t start = meter.tick + NOTICE_MS;
    int64_t failures = totals->failures;
    int before = sent;
    c->demand = 1;
    for (int i=0; i<=2; i++) {
        int64_t t = start + i*NOTICE_MS;
        exit_check(c,t,fresh ? t : start,send_check);
        meter_sample(&meter,t,1,PATH_DIRECT,c);
        assert(sent-before == (i ? 4 : 2));
        if (i < 2) assert(totals->failures == failures);
    }
    assert(!c->round && c->state == (fresh ? INTERNET_OFFLINE : INTERNET_UNKNOWN));
}

static void verdicts(void) {
    meter_start(&meter,PATH_LEASE_MS,"verdicts");
    unrated();
    const char *json = render();
    assert(strstr(json,"\"schema\":2,") && strstr(json,"\"version\":\"" XTRIM_SCORE_VERSION "\""));
    assert(strstr(json,"\"minMs\":60000,") && strstr(json,"\"leaseMs\":15000,"));
    assert(!strstr(json,"\"per100h\"") && !strstr(json,"\"lastMs\"") &&
           !strstr(json,"\"recoveryRate\"") && !strstr(json,"\"observations\"") &&
           !strstr(json,"\"score5m\"") && !strstr(json,"\"startLoss\"") &&
           !strstr(json,"\"slowLoss\"") && !strstr(json,"\"repeatLoss\"") && !strstr(json,"\"openLoss\""));
    ExitCheck c = {0};
    timeout_check(&c,0);
    assert(!totals->incidents && !totals->failures && totals->checking == 2*NOTICE_MS);
    timeout_check(&c,1);
    assert(incident_open(totals) && totals->incidents == 1 && totals->failures == 1);
    timeout_check(&c,1);
    assert(totals->incidents == 1 && totals->failures == 2);
    assert(!totals->recent[0].relay && totals->recent[0].failures == 2);
    assert(totals->offline == 3*NOTICE_MS);

    // An unobserved gap costs at most the remainder of the last verdict's lease.
    int64_t t = meter.tick + PATH_LEASE_MS + NOTICE_MS;
    int64_t unknown = totals->unknown;
    meter_sample(&meter,t,1,PATH_DIRECT,&c);
    int64_t down = 3*NOTICE_MS + PATH_LEASE_MS;
    assert(meter.kind == M_UNKNOWN && totals->offline == down && totals->unknown == unknown + NOTICE_MS);
    assert(incident_open(totals) && totals->recent[0].state == I_GAP_OPEN && !totals->recoveries);
    for (int i=0; i<2; i++,t+=NOTICE_MS) meter_sample(&meter,t,0,PATH_UNKNOWN,&c);
    for (int i=0; i<2; i++,t+=NOTICE_MS) meter_sample(&meter,t,1,PATH_RECOVERING,&c);
    exit_success(&c,t);
    meter_sample(&meter,t,1,PATH_RELAY,&c);
    meter_sample(&meter,t+1,1,PATH_RELAY,&c);
    assert(totals->local == 2*NOTICE_MS && totals->local_count == 1);
    assert(totals->peer == 2*NOTICE_MS && totals->peer_count == 1);
    assert(totals->incidents == 1 && !totals->recoveries && !incident_open(totals));
    assert(totals->gapped == 1 && !totals->interrupted && totals->recent[0].state == I_GAPPED);
    assert(totals->failures == 2 && totals->online == 1);
    assert(totals->recent[0].ms == down && totals->longest == down && !totals->recovered_ms);
    assert(totals->recent[0].elapsed == down + 5*NOTICE_MS);
    assert(strstr(render(),"\"open\":false") && strstr(render(),"\"gapped\":1,"));
    c = (ExitCheck){.state=INTERNET_OFFLINE, .observed=t+NOTICE_MS};
    meter_sample(&meter,c.observed,1,PATH_RELAY,&c);
    meter_sample(&meter,c.observed+1,1,PATH_DIRECT,&c);
    assert(totals->recent[0].relay && totals->recent[0].failures == 1);
    assert(strstr(render(),",1,1,1,1,1,1|") && strstr(render(),",6,0,0,2,31000\""));
    meter_close(&meter,meter.tick);

    // A still-fresh negative result is inapplicable after losing the local
    // network or the selected member. Neither can open an incident by itself.
    meter_start(&meter,t,"disconnected");
    c = (ExitCheck){.state=INTERNET_OFFLINE, .observed=t};
    meter_sample(&meter,t,0,PATH_UNKNOWN,&c);
    meter_sample(&meter,t+NOTICE_MS,1,PATH_RECOVERING,&c);
    meter_sample(&meter,t+2*NOTICE_MS,-1,PATH_UNKNOWN,&c);
    // The previous verdict is still within its lease when the path returns.
    meter_sample(&meter,t+3*NOTICE_MS,1,PATH_DIRECT,&c);
    assert(totals->local == NOTICE_MS && totals->peer == NOTICE_MS);
    assert(!totals->incidents && !totals->failures && !totals->offline && meter.kind == M_UNKNOWN);
    c.observed = t+4*NOTICE_MS;
    meter_sample(&meter,c.observed,1,PATH_DIRECT,&c);
    assert(totals->incidents == 1 && totals->failures == 1);
    unrated();
    meter_close(&meter,meter.tick);
    puts("Exit metrics: two-round verdicts, repeated failure, observation gaps and recovery passed");
}

// Keep the verdict fresh throughout the interval. Time advances in memory only.
static void interval(int local, int path, int state, int64_t ms) {
    int64_t end = meter.tick + ms;
    for (int64_t t=meter.tick; t<end; t+=NOTICE_MS) {
        ExitCheck c = {.state=state, .observed=t};
        meter_sample(&meter,t,local,path,&c);
    }
    meter_elapsed(&meter,end);
}

static void measure(int state, int64_t ms) {
    interval(1,PATH_DIRECT,state,ms);
}

static void scores(void) {
    meter_start(&meter,PATH_LEASE_MS,"scores");
    measure(INTERNET_ONLINE,20000);
    unrated();
    measure(INTERNET_OFFLINE,20000);
    ExitView v = meter_view(&meter);
    assert(v.minute.bad == 20000 && v.minute.starts == 1);
    assert(strstr(render(),"\"open\":true") && strstr(render(),"\"currentMs\":20000,"));
    unrated();
    assert(strstr(render(),"\"availability\":50.00"));
    measure(INTERNET_ONLINE,4000);
    assert(!incident_open(totals) && totals->recoveries == 1);
    measure(INTERNET_OFFLINE,4000);
    assert(totals->relapse == 1 && totals->recent[0].relapse);
    measure(INTERNET_ONLINE,11999);
    unrated();
    measure(INTERNET_ONLINE,1);
    v = meter_view(&meter);
    assert(v.minute.good == 36000 && v.minute.bad == 24000);
    assert(v.minute.starts == 2 && totals->recoveries == 2 && !totals->gapped);
    assert(totals->recent[0].elapsed == 4000 && totals->longest == 20000 && totals->recovered_ms == 24000);
    // Every measured second counts once, even during a long outage or relapse.
    assert(strstr(render(),"\"score\":60.00") && strstr(render(),"\"downLoss\":40.00"));
    assert(strstr(render(),"\"searchLoss\":0.00") && strstr(render(),"\"relapses\":1,"));
    measure(INTERNET_ONLINE,48000);
    v = meter_view(&meter);
    assert(v.minute.good == 60000 && !v.minute.bad && !v.minute.starts);
    assert(strstr(render(),"\"score\":77.78"));
    measure(INTERNET_ONLINE,192000);
    v = meter_view(&meter);
    assert(v.five.good == 276000 && v.five.bad == 24000 && v.five.starts == 2);
    measure(INTERNET_ONLINE,48000);
    v = meter_view(&meter);
    assert(v.five.good == 300000 && !v.five.bad && !v.five.starts);
    assert(strstr(render(),"\"score\":93.10") && totals->incidents == 2);
    measure(INTERNET_OFFLINE,1);
    assert(totals->relapse == 1 && !totals->recent[0].relapse);
    meter_close(&meter,meter.tick);

    // Crossing an event boundary by 1 ms removes the event from the window,
    // without erasing its cost from the cumulative score.
    meter_start(&meter,PATH_LEASE_MS,"boundary");
    measure(INTERNET_ONLINE,1000);
    measure(INTERNET_OFFLINE,1500);
    measure(INTERNET_ONLINE,58500);
    v = meter_view(&meter);
    assert(v.minute.good == 58500 && v.minute.bad == 1500 && v.minute.starts == 1);
    assert(strstr(render(),"\"score\":97.54"));
    measure(INTERNET_ONLINE,1);
    v = meter_view(&meter);
    assert(v.minute.good == 58501 && v.minute.bad == 1499 && !v.minute.starts);
    assert(strstr(render(),"\"score\":97.54"));
    assert(v.five.bad == 1500 && v.five.starts == 1);
    measure(INTERNET_ONLINE,239999);
    v = meter_view(&meter);
    assert(v.five.good == 298500 && v.five.bad == 1500 && v.five.starts == 1);
    measure(INTERNET_ONLINE,1);
    v = meter_view(&meter);
    assert(v.five.good == 298501 && v.five.bad == 1499 && !v.five.starts);
    meter_close(&meter,meter.tick);
    meter_start(&meter,PATH_LEASE_MS,"boundary");
    v = meter_view(&meter);
    assert(!v.minute.good && !v.minute.bad && !v.five.good && !v.five.bad);
    assert(strstr(render(),"\"fiveMs\":0,") && strstr(render(),"\"score\":99.50"));
    v.totals.online = INT64_C(4294967297);
    char json[SCORE_JSON];
    assert(meter_json(json,sizeof json,&v) && strstr(json,"\"onlineMs\":4294967297,"));
    assert(strstr(json,"\"score\":99.99")); // A small loss cannot round to perfect.
    char small[8];
    assert(!meter_json(small,sizeof small,&v));
    v.timeline[0] = '"';
    assert(!meter_json(json,sizeof json,&v));
    meter_close(&meter,meter.tick);

    // A mixed second at the left edge is clipped at the actual transition.
    meter_start(&meter,PATH_LEASE_MS,"fractional");
    measure(INTERNET_ONLINE,750);
    measure(INTERNET_OFFLINE,1500);
    measure(INTERNET_ONLINE,58500);
    for (int i=0; i<2; i++) {
        v = meter_view(&meter);
        assert(v.minute.good + v.minute.bad == 60000 && v.minute.starts == 1-i);
        assert(v.minute.bad == 1500-i);
        assert(v.five.bad == 1500 && totals->offline == 1500 && totals->online == 59250+i);
        measure(INTERNET_ONLINE,1);
    }
    meter_close(&meter,meter.tick);
    meter_start(&meter,PATH_LEASE_MS,"flaps");
    for (int i=0;i<3;i++) {
        measure(INTERNET_ONLINE,100);
        interval(1,PATH_RECOVERING,INTERNET_UNKNOWN,100);
    }
    measure(INTERNET_ONLINE,59750);
    v=meter_view(&meter);
    assert(v.minute.searches==1 && v.minute.peer==150 && v.minute.good==59850);
    assert(v.five.searches==3 && v.five.peer==300 && totals->peer_count==3);
    assert(!totals->incidents && !totals->offline);
    meter_close(&meter,meter.tick);
    puts("Exit metrics: cumulative durations, minimum sample, one- and five-minute boundaries passed");
}

static void coverage(void) {
    meter_start(&meter,PATH_LEASE_MS,"search");
    measure(INTERNET_ONLINE,60000);
    assert(strstr(render(),"\"score\":100.00"));
    // A perfect minute followed by ten minutes without a path used to stay perfect.
    interval(1,PATH_RECOVERING,INTERNET_UNKNOWN,600000);
    ExitView v = meter_view(&meter);
    assert(v.minute.peer == 60000 && v.five.peer == 300000 && !v.five.searches);
    assert(totals->peer_count == 1 && !totals->incidents && !totals->failures);
    assert(strstr(render(),"\"score\":9.09") && strstr(render(),"\"searchLoss\":90.91"));
    assert(strstr(render(),"\"downLoss\":0.00") && strstr(render(),"\"availability\":100.00"));
    meter_close(&meter,meter.tick);

    meter_start(&meter,PATH_LEASE_MS,"search-only");
    interval(1,PATH_RECOVERING,INTERNET_UNKNOWN,60000);
    unrated();
    assert(strstr(render(),"\"availability\":null"));
    meter_close(&meter,meter.tick);

    meter_start(&meter,PATH_LEASE_MS,"coverage");
    measure(INTERNET_ONLINE,60000);
    measure(INTERNET_UNKNOWN,59999);
    assert(strstr(render(),"\"score\":100.00"));
    measure(INTERNET_CHECKING,1);
    unrated();
    measure(INTERNET_UNKNOWN,240000);
    v = meter_view(&meter);
    assert(v.minute.other == 60000 && v.five.other == 300000);
    assert(strspn(v.timeline,"?") == SCORE_MINUTE);
    assert(strstr(render(),"\"coverage\":16.67"));
    unrated();
    meter_close(&meter,meter.tick);

    // In 70 s, 40 s have an internet verdict, 60 s count toward stability.
    meter_start(&meter,PATH_LEASE_MS,"mixed");
    measure(INTERNET_ONLINE,30000);
    interval(1,PATH_RECOVERING,INTERNET_UNKNOWN,20000);
    interval(0,PATH_UNKNOWN,INTERNET_UNKNOWN,5000);
    measure(INTERNET_CHECKING,5000);
    measure(INTERNET_OFFLINE,10000);
    v = meter_view(&meter);
    assert(v.minute.good == 20000 && v.minute.bad == 10000 && v.minute.peer == 20000);
    assert(v.minute.local == 5000 && v.minute.other == 5000 && v.minute.starts == 1 && v.minute.searches == 1);
    assert(v.five.good == 30000 && v.five.bad == 10000 && v.five.peer == 20000);
    const char *json = render();
    assert(strstr(json,"\"score\":50.00") && strstr(json,"\"availability\":75.00"));
    assert(strstr(json,"\"downLoss\":16.67") && strstr(json,"\"searchLoss\":33.33"));
    assert(strstr(json,"\"coverage\":57.14") && strstr(json,"\"scoreCoverage\":85.71"));
    assert(strstr(json,"\"assessedMs\":60000,") && strstr(json,"\"monitoredMs\":70000,"));
    assert(strstr(json,"\"minuteMs\":60000,") && strstr(json,"\"fiveMs\":70000,"));
    assert(strstr(json,"\"minuteSearchMs\":20000,") && strstr(json,"\"minuteOfflineMs\":10000,"));
    assert(strstr(json,"\"minuteSearches\":1,") && strstr(json,"\"minuteOutages\":1,"));
    meter_close(&meter,meter.tick);
    puts("Exit metrics: search vs. outage, local loss, insufficient evidence and coverage passed");
}

static void gaps(void) {
    meter_start(&meter,PATH_LEASE_MS,"gaps");
    measure(INTERNET_OFFLINE,1000);
    interval(1,PATH_RECOVERING,INTERNET_UNKNOWN,59000);
    assert(incident_open(totals) && totals->recent[0].state == I_GAP_OPEN);
    assert(strstr(render(),",1000,7,0,0,1,60000\""));
    measure(INTERNET_ONLINE,1000);
    assert(totals->gapped == 1 && !totals->recoveries && !totals->recovered_ms);
    assert(totals->recent[0].ms == 1000 && totals->recent[0].elapsed == 60000);
    assert(strstr(render(),",1000,6,0,0,1,60000\""));
    meter_close(&meter,meter.tick);

    // The first verdict on wake can be online. Neither the long sleep nor
    // the 15 s lease is a verified recovery duration, even with no poll in between.
    meter_start(&meter,PATH_LEASE_MS,"sleep");
    int64_t start = meter.tick;
    ExitCheck c = {.state=INTERNET_OFFLINE, .observed=start};
    meter_sample(&meter,start,1,PATH_DIRECT,&c);
    exit_success(&c,start+60000);
    meter_sample(&meter,c.observed,1,PATH_DIRECT,&c);
    assert(totals->offline == PATH_LEASE_MS && totals->unknown == 60000-PATH_LEASE_MS);
    assert(totals->gapped == 1 && !totals->recoveries && totals->recent[0].elapsed == 60000);
    assert(totals->recent[0].ms == PATH_LEASE_MS && !totals->recovered_ms);
    // A long clock jump must clear both windows and retain 64-bit totals.
    int64_t wake = meter.tick + INT64_C(4294967297);
    meter_sample(&meter,wake,1,PATH_DIRECT,&c);
    ExitView v = meter_view(&meter);
    assert(v.minute.other == 60000 && v.five.other == 300000 && !v.five.starts && !v.five.good);
    assert(totals->online == PATH_LEASE_MS && totals->unknown == wake-start-2*PATH_LEASE_MS);
    assert(strspn(v.timeline,"?") == SCORE_MINUTE);
    meter_elapsed(&meter,wake-100);
    assert(meter.tick == wake && totals->unknown == wake-start-2*PATH_LEASE_MS);
    meter_sample(&meter,wake-100,1,PATH_RECOVERING,&c);
    assert(meter.tick == wake && meter.kind == M_UNKNOWN && !totals->peer_count);
    unrated();
    meter_close(&meter,meter.tick);
    puts("Exit metrics: lost path, observation lease, sleep and clock jumps passed");
}

// Fixed previous on-disk layout. Do not use the current record definitions
// here: changing their fields must never silently change this fixture.
static void legacy(void) {
    struct {
        uint8_t sum[32];
        struct {
            int64_t since, online, offline, unknown, local, peer, checking;
            int64_t incidents, recoveries, interrupted, relapse, recovered_ms, longest, last;
            int64_t local_count, peer_count, observations, failures;
            struct {
                int64_t at, ms, failures;
                int state, relapse, relay;
            } recent[8];
            uint16_t bins[301][6];
        } history;
    } record = {.history={
        .since=1000, .online=90000, .offline=5000, .peer=5000, .peer_count=1,
        .incidents=2, .recoveries=1, .relapse=1, .failures=3, .observations=87,
        .recovered_ms=3000, .last=3000, .longest=3000,
        .recent={{1100,2000,1,1,1,1},{1050,3000,2,3,0,0}}, .bins={{200,0,0,1,0,0}}
    }};
    assert(sizeof record == 4112);
    axis_sha3(record.sum,(uint8_t *)&record.history,sizeof record.history);
    assert(record_write("legacy",&record,sizeof record,0));
    for (int i=0; i<2; i++) {
        meter_start(&meter,PATH_LEASE_MS,"legacy");
        assert(meter.saved && totals->since == 1000 && totals->incidents == 2 && totals->failures == 3);
        assert(totals->interrupted == 1 && totals->legacy_recoveries == 1 && !totals->recoveries);
        assert(!totals->recovered_ms && !totals->gapped && totals->relapse == 1);
        assert(incident_open(totals) && totals->recent[1].state == I_LEGACY);
        assert(strstr(render(),"\"legacyRecoveries\":1,") && strstr(render(),"\"score\":90.00"));
        assert(strstr(render(),"1100,2000,2,1,1,1,-1|1050,3000,5,0,0,2,-1"));
        assert(strstr(render(),"\"minuteMs\":0,") && strstr(render(),"\"fiveMs\":0,"));
        if (i == 0) meter_close(&meter,meter.tick);
    }
    measure(INTERNET_ONLINE,1000);
    assert(totals->recent[0].state == I_RECONNECTED && totals->recent[0].elapsed == -1);
    measure(INTERNET_OFFLINE,2000);
    measure(INTERNET_ONLINE,1000);
    assert(totals->legacy_recoveries == 1 && totals->recoveries == 1 && totals->recovered_ms == 2000);
    meter_close(&meter,meter.tick);
    puts("Exit metrics: legacy recovery classification, cumulative history and idempotent migration passed");
}

static void records(void) {
    for (int i=0; i<3; i++) memset(roster.nodes[i].admission,10+i,32);
    assert(meter_select(&meter,1,PATH_LEASE_MS));
    char file[sizeof meter.file];
    strcpy(file,meter.file);
    struct stat st;
    assert(meter.saved && !stat(file,&st) && !(st.st_mode & 077));
    measure(INTERNET_OFFLINE,2500);
    meter_select(&meter,-1,meter.tick);
    assert(!meter.file[0] && !totals->incidents);
    for (int i=0; i<2; i++) {
        meter_select(&meter,1,PATH_LEASE_MS);
        assert(totals->interrupted == 1 && incident_open(totals) && totals->incidents == 1);
        measure(INTERNET_OFFLINE,500);
        meter_close(&meter,meter.tick);
    }
    meter_select(&meter,1,PATH_LEASE_MS);
    measure(INTERNET_ONLINE,1000);
    assert(!incident_open(totals) && totals->interrupted == 1 && !totals->recoveries);
    assert(totals->recent[0].ms == 3500 && !totals->recovered_ms && totals->recent[0].state == I_RECONNECTED);
    assert(totals->recent[0].elapsed == -1 && !totals->gapped && !totals->legacy_recoveries);
    Card tmp = roster.nodes[1];
    roster.nodes[1] = roster.nodes[2];
    roster.nodes[2] = tmp;
    strcpy(roster.info[2].name,"renamed");
    assert(!meter_select(&meter,2,meter.tick));
    assert(!strcmp(meter.file,file) && totals->online == 1000);
    assert(meter_select(&meter,1,meter.tick));
    assert(strcmp(meter.file,file) && !totals->incidents);
    uint8_t *scope[] = {network_id, roster.nodes[0].admission, roster.nodes[2].admission};
    for (size_t i=0; i<sizeof scope/sizeof *scope; i++) {
        (*scope[i])++;
        assert(meter_select(&meter,2,meter.tick));
        assert(strcmp(meter.file,file) && !totals->incidents && !totals->online);
        (*scope[i])--;
        assert(meter_select(&meter,2,meter.tick));
        assert(!strcmp(meter.file,file) && totals->incidents == 1 && totals->online == 1000);
    }
    meter_close(&meter,meter.tick);

    assert(!chmod(file,0644));
    errno = ENOENT; // an old errno must not make an unreadable record look absent
    meter_select(&meter,2,PATH_LEASE_MS);
    assert(!meter.saved && !totals->incidents);
    meter_close(&meter,meter.tick);
    assert(!chmod(file,0600));
    int fd = open(file,O_RDWR);
    unsigned char byte;
    assert(fd >= 0 && read(fd,&byte,1) == 1);
    byte ^= 1;
    assert(pwrite(fd,&byte,1,0) == 1 && !close(fd));
    meter_select(&meter,2,PATH_LEASE_MS);
    assert(!totals->incidents && !meter.saved && !totals->online);
    measure(INTERNET_ONLINE,1000);
    assert(strstr(render(),"\"persisted\":false"));
    meter_close(&meter,meter.tick);
    fd = open(file,O_RDONLY);
    unsigned char actual;
    assert(fd >= 0 && read(fd,&actual,1) == 1 && actual == byte && !close(fd));
    puts("Exit metrics: restart, reordering, network and admission scope, damaged records passed");
}

int main(void) {
    char dir[] = "exit-metrics-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir)); // path-cache.sh removes the entire private test home
    verdicts();
    scores();
    coverage();
    gaps();
    legacy();
    records();
}
