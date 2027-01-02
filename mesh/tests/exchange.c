// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// Members that know no address of each other, as behind a provider's NAT. Only public address
// discovery and the encrypted exchange can join them. Every pair must meet, whatever the length
// of the list and whenever the services become known.
#include "paths.h"
#include <netdb.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>

enum { MEMBERS = 5, SERVICES = 4, BROKERS = 2, SPEED = 5, LIMIT_MS = 120000, LATE_MS = 5000,
       BACK_MS = 20000 /* to four members, one search after the other */,
       MATRIX_LIMIT_MS = 60000, MATRIX_HOLD_MS = 5000 };
static int broker_ms = 150; // one way through a broker
static int stun_ms;         // until an observer answers
_Noreturn void net_fail(const char *why) {
    fprintf(stderr, "exchange test: %s\n", why);
    exit(1);
}
#undef sendto
#undef recvfrom
#undef recvmsg
#undef connect
#undef getaddrinfo
#undef freeaddrinfo
#undef clock_gettime
ssize_t sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
ssize_t recvfrom(int, void *, size_t, int, struct sockaddr *, socklen_t *);
int connect(int, const struct sockaddr *, socklen_t);
int clock_gettime(clockid_t, struct timespec *);
#include "nat.h"
static uint16_t member_port[NAT_MEMBERS], stun_port[SERVICES], broker_port[BROKERS];
static int members = MEMBERS, trial;
enum { READY, LATE, POOL, AWAY, CELLULAR, NO_NAMES, TRIALS, MATRIX };
static const char *names[] = {"all services", "late services", "address pool", "away from a proxy", "cellular", "no lookups"};
static int64_t born;
int wire_clock(clockid_t id, struct timespec *t) { // the leases pass faster than real time
    int rc = clock_gettime(id, t);
    int64_t ns = (t->tv_sec * 1000000000LL + t->tv_nsec) * SPEED;
    t->tv_sec = ns / 1000000000, t->tv_nsec = ns % 1000000000;
    return rc;
}
ssize_t wire_send(int fd, const void *b, size_t n, int flags, const struct sockaddr *to, socklen_t len) {
    if (!to) return send(fd, b, n, flags);
    if (to->sa_family != AF_INET || nat[me].type == NO_UDP) return n;
    Outer target = from_socket((const struct sockaddr_in *)to);
    int net = (target.ip >> 16) - 0x0b00, member = net - 1;
    int service = net == SERVICE_NET && (target.ip & 255) - 1 < SERVICES;
    // LAN broadcasts and stale hints. Nothing leaves this test.
    if (!service && (member < 0 || member >= members || member == me)) return n;
    Outer source = translate(local_port(fd), target);
    if (!source.ip) return n; // refused silently, as firewalls do
    uint16_t port = service ? stun_port[(target.ip & 255) - 1] : admit(member, target, source);
    return port ? deliver(fd, b, n, source, port) : (ssize_t)n;
}
ssize_t wire_receive(int fd, void *b, size_t n, int flags, struct sockaddr *from, socklen_t *len) {
    Outer source;
    ssize_t r = unwrap(fd, b, n, &source, NULL);
    if (r >= 0 && from) *(struct sockaddr_in *)from = to_socket(source);
    return r;
}
ssize_t wire_recvmsg(int fd, struct msghdr *msg, int flags) {
    msg->msg_controllen = 0;
    return wire_receive(fd, msg->msg_iov[0].iov_base, msg->msg_iov[0].iov_len, flags, msg->msg_name, &msg->msg_namelen);
}
int wire_connect(int fd, const struct sockaddr *to, socklen_t len) {
    Outer target = from_socket((const struct sockaddr_in *)to);
    int broker = (target.ip & 255) - 1;
    if (to->sa_family != AF_INET || (target.ip >> 16) - 0x0b00 != BROKER_NET || broker >= BROKERS) { errno = ENETUNREACH; return -1; }
    struct sockaddr_in real = loopback(broker_port[broker]);
    return connect(fd, (struct sockaddr *)&real, sizeof real);
}
// Names are s0 to s3 and b0, b1. In the late case each member first knows one service of each
// kind, and neighbors know different brokers. The others fail until the network has settled.
// In the last case all start at home, where the router's proxy answers for the brokers. Once they have
// left, its addresses lead nowhere.
int wire_lookup(const char *name, const char *service, const struct addrinfo *hint, struct addrinfo **out) {
    int broker = *name == 'b', i = name[1] - '0';
    if (trial == LATE && i != (broker ? me % BROKERS : 0) && millis() < born + LATE_MS) return EAI_AGAIN;
    if (trial == NO_NAMES) return EAI_AGAIN; // a network that hides every name
    struct { struct addrinfo info; struct sockaddr_in addr; } *r = calloc(1, sizeof *r);
    r->addr = to_socket(outer_address(broker ? BROKER_NET : SERVICE_NET, i, 0));
    if (trial == AWAY && broker && millis() < born + LATE_MS) r->addr.sin_addr.s_addr = htonl(0xc6120901 + i);
    r->info.ai_addr = (struct sockaddr *)&r->addr;
    *out = &r->info;
    return 0;
}
void wire_forget(struct addrinfo *r) { free(r); }

// Below every system's ephemeral range: the hundreds of sockets of a search, here or in a test
// beside this one, must not take a member's port before it binds.
// Groups that run side by side draw from ranges of their own.
enum { FIRST_PORT = 10000, PORTS = 20000, GROUPS = 100 };
static int group, groups = 1;
static int open_port(int type, uint16_t *port) {
    int fd = socket(AF_INET, type, 0);
    CHECK(fd >= 0, "no socket");
    for (int tries = 0; tries < 100; tries++) {
        uint16_t r;
        randombytes((uint8_t *)&r, sizeof r);
        struct sockaddr_in a = loopback(*port = FIRST_PORT + PORTS / groups * group + r % (PORTS / groups));
        if (!bind(fd, (struct sockaddr *)&a, sizeof a)) return fd;
    }
    net_fail("no free port");
}
static void answer_stun(int fd, int service) {
    uint8_t q[1500], r[32] = {1,1,0,12};
    Outer seen;
    uint16_t local;
    if (unwrap(fd, q, sizeof q, &seen, &local) < 20) return;
    struct sockaddr_in a = to_socket(seen);
    memcpy(r + 4, q + 4, 16);
    r[21] = 32, r[23] = 8, r[25] = 1;
    memcpy(r + 26, &a.sin_port, 2);
    memcpy(r + 28, &a.sin_addr, 4);
    for (int j = 0; j < 6; j++) r[26+j] ^= q[j < 2 ? 4+j : 2+j];
    if (!stun_ms) { deliver(fd, r, sizeof r, outer_address(SERVICE_NET, service, 3478), local); return; }
    // A process per slow answer, at most a few dozen in a trial.
    if (fork()) return;
    usleep(stun_ms * 1000 / SPEED);
    deliver(fd, r, sizeof r, outer_address(SERVICE_NET, service, 3478), local);
    _exit(0);
}
// The part of MQTT 3.1.1 that Connect speaks, strict about everything else.
typedef struct { int fd, broker, used, topics; uint8_t topic[2*MEMBERS + 2][32], in[130]; } Client;
static void serve(const int stun[], const int listener[]) {
    static Client c[256];
    int clients = 0;
    for (;;) {
        struct pollfd p[SERVICES + BROKERS + 256];
        int n = 0;
        for (int i = 0; i < SERVICES; i++) p[n++] = (struct pollfd){stun[i], POLLIN, 0};
        for (int i = 0; i < BROKERS; i++) p[n++] = (struct pollfd){listener[i], POLLIN, 0};
        int first = n, known = clients;
        for (int i = 0; i < clients; i++) p[n++] = (struct pollfd){c[i].fd, POLLIN, 0};
        static struct { int64_t due; int fd; uint8_t frame[114]; } late[4096];
        static unsigned sent, queued;
        CHECK(poll(p, n, sent == queued ? -1 : 2) >= 0, "fixture poll");
        for (; sent != queued && late[sent % 4096].due <= millis(); sent++)
            send(late[sent % 4096].fd, late[sent % 4096].frame, 114, 0);
        for (int i = 0; i < SERVICES; i++) if (p[i].revents) answer_stun(stun[i], i);
        for (int i = 0; i < BROKERS; i++) if (p[SERVICES + i].revents) {
            CHECK(clients < 256, "the exchange opens too many connections");
            c[clients++] = (Client){.fd = accept(listener[i], NULL, NULL), .broker = i};
        }
        for (int i = 0; i < known; i++) {
            Client *k = c + i;
            if (k->fd < 0 || !p[first + i].revents) continue;
            int want = k->used < 2 ? 2 : 2 + k->in[1];
            CHECK(want <= (int)sizeof k->in, "oversized frame");
            int got = recv(k->fd, k->in + k->used, want - k->used, 0);
            if (got <= 0) { close(k->fd); k->fd = -1; continue; }
            k->used += got;
            if (k->used < 2 || k->used < 2 + k->in[1]) continue;
            k->used = 0;
            if (k->in[0] == 16) send(k->fd, (uint8_t[]){32,2,0,0}, 4, 0);
            else if (k->in[0] == 130) {
                CHECK(k->in[1] == 37 && (k->in[2] || k->in[3]) && k->topics < 2*MEMBERS + 2, "bad subscription");
                memcpy(k->topic[k->topics++], k->in + 6, 32);
                send(k->fd, (uint8_t[]){144,3,k->in[2],k->in[3],0}, 5, 0);
            } else {
                CHECK(k->in[0] == 48 && k->in[1] == 112, "unexpected frame");
                for (int j = 0; j < clients; j++)
                    for (int t = 0; c[j].fd >= 0 && c[j].broker == k->broker && t < c[j].topics; t++)
                        if (!memcmp(c[j].topic[t], k->in + 4, 32)) {
                            CHECK(queued - sent < 4096, "broker queue");
                            late[queued % 4096].due = millis() + broker_ms;
                            late[queued % 4096].fd = c[j].fd;
                            memcpy(late[queued++ % 4096].frame, k->in, 114);
                        }
            }
        }
    }
}
static void receive(int peer, const uint8_t *data, size_t n) {}
static void carry(int peer, const void *data, size_t n) {}
static int64_t *met_after; // in shared memory: per member, until every path held, or -1
static int join(const Peer *peers) {
    setvbuf(stdout, NULL, _IOLBF, 0); // members end without flushing
    ConnectHost host = {.context = "exchange test", .port = member_port[me], .receive = receive, .signal = carry};
    host.instance[0] = me + 1;
    setenv("AXIS_INVITE_STUN", "s0:3478,s1:3478,s2:3478,s3:3478", 1);
    setenv("AXIS_HINT_MQTT", "b0:1883,b1:1883", 1);
    now = born = millis();
    connect_open(&host, peers, members + 1, me);
    CHECK(udp[0] >= 0, "another program took the test port");
    discovery_init(0, 1);
    ServiceAddress kept[SERVICE_NAMES];
    if (trial == NO_NAMES) { // but an earlier run knew them
        int n = 0;
        for (int k = 0; k < SERVICES + BROKERS; k++, n++) {
            char name[16];
            int broker = k >= SERVICES, i = broker ? k - SERVICES : k;
            struct sockaddr_in a = to_socket(outer_address(broker ? BROKER_NET : SERVICE_NET, i, 0));
            snprintf(name, sizeof name, "%c%d:%d", broker ? 'b' : 's', i, broker ? 1883 : 3478);
            axis_sha3(kept[n].id, (const uint8_t *)name, strlen(name));
            memcpy(kept[n].v4, &a.sin_addr, 4);
        }
        discovery_import(kept, n);
    }
    int met = 0, held = 0, slow = 0;
    int64_t since = 0, again = 0;
    // Hold every path for a lease, then answer for another while the others finish.
    int64_t linger = trial == CELLULAR ? 5 * PATH_LEASE_MS : 2 * PATH_LEASE_MS, hold = PATH_LEASE_MS, limit = LIMIT_MS;
    if (trial == MATRIX) hold = MATRIX_HOLD_MS, linger = 2 * hold, limit = MATRIX_LIMIT_MS;
    while (now < born + limit && !(held && now >= since + linger)) {
        now = millis();
        static int left;
        if (trial == AWAY && !left && now >= born + LATE_MS) left = 1, connect_network_changed();
        connect_tick();
        met = 0;
        for (int i = 0; i < members; i++) met += i != me && connect_rtt(i) >= 0;
        if (met < members - 1 && !held) since = now;
        held |= met == members - 1 && now >= since + hold;
        // A phone's tunnel stops and starts again at any moment, in the middle of everyone's exchange.
        if (trial == CELLULAR && me == 1 && held && !again) {
            connect_close();
            host.instance[1]++;
            connect_open(&host, peers, members + 1, me);
            again = now;
        } else if (again > 0 && met == members - 1) {
            printf("Reconnected to all in %lld ms\n", (long long)(now - again));
            slow = now - again > BACK_MS;
            again = -1;
        }
        struct pollfd p[1 + ALTERNATES + SLOTS] = {{udp[0], POLLIN, 0}};
        int extra = connect_watches(p + 1);
        if (poll(p, 1 + extra, 10) <= 0) continue;
        now = millis();
        connect_ready(p + 1, extra);
        if (p[0].revents & POLLIN) connect_read(0);
    }
    met_after[me] = held ? since - born : -1;
    if (trial == MATRIX) return held;
    Addr services[8];
    int observers = exit_observers(services, 8), brokers = exit_brokers(services, 8);
    if (again > 0) slow = 1;
    if (slow) fprintf(stderr, "member %d (%s): came back too slowly\n", me, names[trial]);
    if (!held || observers < SERVICES || brokers < BROKERS)
        fprintf(stderr, "member %d (%s): %d of %d peers, %d of %d STUN, %d of %d brokers\n", me,
                names[trial], met, members - 1, observers, SERVICES, brokers, BROKERS);
    return held && !slow && observers == SERVICES && brokers == BROKERS;
}
// One network of its own, its services included. Returns whether every member held all its paths.
static int meet(const int *types) {
    int stun[SERVICES], listener[BROKERS], hold[NAT_MEMBERS], status, ok = 1;
    nat_open(types, members);
    met_after = mmap(NULL, NAT_MEMBERS * sizeof *met_after, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    CHECK(met_after != MAP_FAILED, "no shared memory");
    for (int i = 0; i < SERVICES; i++) stun[i] = open_port(SOCK_DGRAM, &stun_port[i]);
    for (int i = 0; i < BROKERS; i++) CHECK(!listen(listener[i] = open_port(SOCK_STREAM, &broker_port[i]), 64), "listen");
    for (int i = 0; i < members; i++) hold[i] = open_port(SOCK_DGRAM, &member_port[i]);
    for (int i = 0; i < members; i++) close(hold[i]);
    pid_t fixture = fork(), child[NAT_MEMBERS];
    if (!fixture) serve(stun, listener);
    for (me = 0; me < members; me++) {
        met_after[me] = -1;
        if ((child[me] = fork())) continue;
        Peer peers[NAT_MEMBERS + 1] = {0}; // and one that is always away
        for (int i = 0; i <= members; i++) {
            peers[i].key[0] = i + 1;
            snprintf((char *)peers[i].inner, sizeof peers[i].inner, "10.255.255.%d", i + 1);
            // One secret per pair, the same on both sides.
            if (i != me) peers[i].secret[0] = 1 << i | 1 << me;
        }
        _exit(!join(peers));
    }
    for (int i = 0; i < members; i++) ok &= waitpid(child[i], &status, 0) == child[i] && !status;
    kill(fixture, SIGKILL);
    waitpid(fixture, &status, 0);
    return ok;
}
static int ascending(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
// Every pair of networks, `rounds` times. Prints one line per pair: both names, meetings, attempts and
// the median and slowest time in ms. Attempts that fail end at MATRIX_LIMIT_MS.
static int matrix(int rounds, int jobs, int only_a, int only_b) {
    enum { PAIRS = NETWORKS * (NETWORKS + 1) / 2, MOST = 100 };
    int pairs[PAIRS][2], count = 0, running = 0, next = 0;
    pid_t using[GROUPS] = {0};
    CHECK(rounds > 0 && rounds <= MOST && jobs > 0 && jobs <= GROUPS, "use: exchange matrix ROUNDS JOBS");
    for (int a = 0; a < NETWORKS; a++) for (int b = a; b < NETWORKS; b++)
        if (only_a < 0 || (a == only_a && b == only_b)) pairs[count][0] = a, pairs[count++][1] = b;
    int (*took)[MOST] = mmap(NULL, sizeof(int[PAIRS][MOST]), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    CHECK(took != MAP_FAILED, "no shared memory");
    members = 2, trial = MATRIX;
    while (next < count * rounds || running) {
        if (next < count * rounds && running < jobs) {
            int pair = next % count, round = next / count;
            next++, running++;
            for (group = 0; using[group]; group++);
            if ((using[group] = fork())) continue;
            groups = jobs;
            const char *keep = getenv("MATRIX_LOG"); // a directory for the members' own words
            char file[512] = "/dev/null";
            if (keep) snprintf(file, sizeof file, "%s/%d-%d-%d.log", keep, pairs[pair][0], pairs[pair][1], round);
            if (!freopen(file, "a", stdout) || !freopen(file, "a", stderr)) _exit(1);
            int ok = meet(pairs[pair]);
            int64_t slower = met_after[0] > met_after[1] ? met_after[0] : met_after[1];
            took[pair][round] = ok ? (int)slower + 1 : 0;
            _exit(0);
        }
        pid_t done = wait(NULL);
        for (int i = 0; i < GROUPS; i++) if (done > 0 && using[i] == done) using[i] = 0, running--;
    }
    for (int i = 0; i < count; i++) {
        int good[MOST], n = 0;
        for (int r = 0; r < rounds; r++) if (took[i][r]) good[n++] = took[i][r];
        qsort(good, n, sizeof *good, ascending);
        printf("%s | %s | %d | %d | %d | %d\n", network[pairs[i][0]].name, network[pairs[i][1]].name, n, rounds,
               n ? good[n/2] : -1, n ? good[n-1] : -1);
    }
    return 0;
}
int main(int argc, char **argv) {
    setenv("AXIS_MESH_IPV4_ONLY", "1", 1);
    signal(SIGPIPE, SIG_IGN);
    // How much harder a network can get before a method fails.
    if (getenv("MATRIX_OTHERS")) others_per_second = atoi(getenv("MATRIX_OTHERS"));
    if (getenv("MATRIX_FLOWS")) most_flows = atoi(getenv("MATRIX_FLOWS"));
    if (getenv("MATRIX_STUN_MS")) stun_ms = atoi(getenv("MATRIX_STUN_MS"));
    if (getenv("MATRIX_PORTS")) most_ports = atoi(getenv("MATRIX_PORTS"));
    if (getenv("MATRIX_IDLE")) idle_seconds = atoi(getenv("MATRIX_IDLE"));
    if (getenv("MATRIX_BROKER_MS")) broker_ms = atoi(getenv("MATRIX_BROKER_MS"));
    if (argc > 3 && !strcmp(argv[1], "matrix"))
        return matrix(atoi(argv[2]), atoi(argv[3]), argc > 5 ? atoi(argv[4]) : -1, argc > 5 ? atoi(argv[5]) : -1);
    pid_t run[TRIALS];
    for (trial = 0; trial < TRIALS; trial++) {
        if ((run[trial] = fork())) continue;
        group = trial, groups = TRIALS;
        int types[MEMBERS] = {BY_PORT, BY_PORT, BY_PORT, BY_PORT, BY_PORT};
        if (trial == POOL || trial == CELLULAR) types[0] = HOME_POOL;
        if (trial == CELLULAR) types[1] = RANDOM;
        _exit(!meet(types));
    }
    int ok = 1, status;
    for (int i = 0; i < TRIALS; i++) ok &= waitpid(run[i], &status, 0) == run[i] && !status;
    CHECK(ok, "members without a public address did not all meet");
    printf("Exchange: all %d pairs met without a known address, also with late services, behind an address pool,\n          after leaving a proxy's network and between a home line and a phone's random ports\n", MEMBERS * (MEMBERS - 1) / 2);
}
