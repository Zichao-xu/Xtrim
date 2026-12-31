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
    assert(strstr(render(),"\"score\":null") && strstr(render(),"\"per100h\":null"));
    assert(strstr(render(),"\"version\":\"" XTRIM_SCORE_VERSION "\""));
    ExitCheck c = {0};
    timeout_check(&c,0);
    assert(!totals->incidents && !totals->observations && totals->checking == 2*NOTICE_MS);
    timeout_check(&c,1);
    assert(incident_open(totals) && totals->incidents == 1 && totals->failures == 1);
    timeout_check(&c,1);
    assert(totals->incidents == 1 && totals->failures == 2 && totals->observations == 2);
    assert(!totals->recent[0].relay && totals->recent[0].failures == 2);
    assert(totals->offline == 3*NOTICE_MS);

    // An unobserved gap costs at most the remainder of the last verdict's lease.
    int64_t t = meter.tick + PATH_LEASE_MS + NOTICE_MS;
    int64_t unknown = totals->unknown;
    meter_sample(&meter,t,1,PATH_DIRECT,&c);
    int64_t down = 3*NOTICE_MS + PATH_LEASE_MS;
    assert(meter.kind == M_UNKNOWN && totals->offline == down && totals->unknown == unknown + NOTICE_MS);
    assert(incident_open(totals) && !totals->recoveries);
    for (int i=0; i<2; i++,t+=NOTICE_MS) meter_sample(&meter,t,0,PATH_UNKNOWN,&c);
    for (int i=0; i<2; i++,t+=NOTICE_MS) meter_sample(&meter,t,1,PATH_RECOVERING,&c);
    exit_success(&c,t);
    meter_sample(&meter,t,1,PATH_RELAY,&c);
    meter_sample(&meter,t+1,1,PATH_RELAY,&c);
    assert(totals->local == 2*NOTICE_MS && totals->local_count == 1);
    assert(totals->peer == 2*NOTICE_MS && totals->peer_count == 1);
    assert(totals->incidents == 1 && totals->recoveries == 1 && !incident_open(totals));
    assert(totals->observations == 3 && totals->failures == 2 && totals->online == 1);
    assert(totals->last == down && totals->longest == down && totals->recovered_ms == down);
    assert(strstr(render(),"\"open\":false") && strstr(render(),"\"recoveryRate\":100.00"));
    c = (ExitCheck){.state=INTERNET_OFFLINE, .observed=t+NOTICE_MS};
    meter_sample(&meter,c.observed,1,PATH_RELAY,&c);
    meter_sample(&meter,c.observed+1,1,PATH_DIRECT,&c);
    assert(totals->recent[0].relay && totals->recent[0].failures == 1);
    assert(strstr(render(),",1,1,1,1,1|") && strstr(render(),",3,0,0,2\""));
    meter_close(&meter,meter.tick);

    // A still-fresh negative result is inapplicable after losing the local
    // network or the selected member. Neither can open an incident by itself.
    meter_start(&meter,t,"disconnected");
    c = (ExitCheck){.state=INTERNET_OFFLINE, .observed=t};
    meter_sample(&meter,t,0,PATH_UNKNOWN,&c);
    meter_sample(&meter,t+NOTICE_MS,1,PATH_RECOVERING,&c);
    meter_sample(&meter,t+2*NOTICE_MS,-1,PATH_UNKNOWN,&c);
    assert(totals->local == NOTICE_MS && totals->peer == NOTICE_MS);
    assert(!totals->incidents && !totals->failures && !totals->offline && meter.kind == M_UNKNOWN);
    assert(strstr(render(),"\"score\":null"));
    meter_close(&meter,meter.tick);
    puts("Exit metrics: two-round verdicts, repeated failure, observation gaps and recovery passed");
}

// Keep the verdict fresh throughout the interval. Time advances in memory only.
static void measure(int state, int64_t ms) {
    int64_t end = meter.tick + ms;
    for (int64_t t=meter.tick; t<end; t+=NOTICE_MS) {
        ExitCheck c = {.state=state, .observed=t};
        meter_sample(&meter,t,1,PATH_DIRECT,&c);
    }
    meter_elapsed(&meter,end);
}

static void scores(void) {
    meter_start(&meter,PATH_LEASE_MS,"scores");
    measure(INTERNET_ONLINE,20000);
    assert(strstr(render(),"\"score\":100.00") && strstr(render(),"\"recoveryRate\":null"));
    measure(INTERNET_OFFLINE,20000);
    ExitView v = meter_view(&meter);
    assert(v.minute.pending == 20000 && v.minute.slow == 20000-PATH_LEASE_MS);
    assert(strstr(render(),"\"open\":true") && strstr(render(),"\"currentMs\":20000,"));
    // 20 s good, 20 s down, one 4 s event, 5 s over lease, 20 s still pending.
    assert(strstr(render(),"\"score\":28.99") && strstr(render(),"\"openLoss\":28.99"));
    assert(strstr(render(),"\"slowLoss\":7.25") && strstr(render(),"\"availability\":50.00"));
    measure(INTERNET_ONLINE,4000);
    assert(meter_view(&meter).minute.pending == 0 && totals->recoveries == 1);
    measure(INTERNET_OFFLINE,4000);
    assert(totals->relapse == 1 && totals->recent[0].relapse);
    assert(strstr(render(),"\"repeatLoss\":5.80"));
    measure(INTERNET_ONLINE,12000);
    v = meter_view(&meter);
    assert(v.minute.good == 36000 && v.minute.bad == 24000);
    assert(v.minute.starts == 2 && v.minute.repeats == 1 && v.minute.slow == 5000);
    assert(totals->last == 4000 && totals->longest == 20000 && totals->recovered_ms == 24000);
    assert(strstr(render(),"\"score\":46.75") && strstr(render(),"\"per100h\":12000.00"));
    measure(INTERNET_UNKNOWN,300000);
    assert(strstr(render(),"\"score\":46.75") && strstr(render(),"\"coverage\":16.67"));
    assert(strspn(meter.timeline,"?") == SCORE_MINUTE);
    measure(INTERNET_ONLINE,48000);
    v = meter_view(&meter);
    assert(v.minute.good == 60000 && !v.minute.bad && !v.minute.starts);
    assert(strstr(render(),"\"score\":100.00") && strstr(render(),"\"score5m\":67.20"));
    measure(INTERNET_ONLINE,192000);
    v = meter_view(&meter);
    assert(v.five.good == 276000 && v.five.bad == 24000 && v.five.starts == 2);
    measure(INTERNET_ONLINE,48000);
    v = meter_view(&meter);
    assert(v.five.good == 300000 && !v.five.bad && !v.five.starts && !v.five.slow);
    assert(strstr(render(),"\"score5m\":100.00") && totals->incidents == 2);
    measure(INTERNET_OFFLINE,1);
    assert(totals->relapse == 1 && !totals->recent[0].relapse);
    meter_close(&meter,meter.tick);

    // The first 750 ms were good. Crossing the exact event boundary by
    // one millisecond drops the event charge, but only 1 ms of downtime.
    meter_start(&meter,PATH_LEASE_MS,"boundary");
    measure(INTERNET_ONLINE,750);
    measure(INTERNET_OFFLINE,1500);
    measure(INTERNET_ONLINE,58500);
    v = meter_view(&meter);
    assert(v.minute.good == 58500 && v.minute.bad == 1500 && v.minute.starts == 1);
    measure(INTERNET_ONLINE,1);
    v = meter_view(&meter);
    assert(v.minute.good == 58501 && v.minute.bad == 1499 && !v.minute.starts);
    assert(v.five.bad == 1500 && v.five.starts == 1);
    measure(INTERNET_ONLINE,239999);
    meter_close(&meter,meter.tick);
    meter_start(&meter,PATH_LEASE_MS,"boundary");
    v = meter_view(&meter);
    assert(v.five.good == 298500 && v.five.bad == 1500 && v.five.starts == 1);
    measure(INTERNET_ONLINE,1);
    v = meter_view(&meter);
    assert(v.five.good == 298501 && v.five.bad == 1499 && !v.five.starts);
    v.totals.online = INT64_C(4294967297);
    char json[SCORE_JSON];
    assert(meter_json(json,sizeof json,&v) && strstr(json,"\"onlineMs\":4294967297,"));
    char small[8];
    assert(!meter_json(small,sizeof small,&v));
    v.timeline[0] = '"';
    assert(!meter_json(json,sizeof json,&v));
    meter_close(&meter,meter.tick);
    puts("Exit metrics: duration, open and relapse penalties, one- and five-minute windows passed");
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
    assert(totals->last == 3500 && !totals->recovered_ms && totals->recent[0].state == I_RECONNECTED);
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
    records();
}
