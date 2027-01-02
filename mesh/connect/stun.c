// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#include "paths.h"
#include <pthread.h>
#ifndef _WIN32
#include <netdb.h>
#endif

// Optional IPv4 Binding observations, isolated from authenticated route selection.
typedef struct {
    Addr server;
    uint8_t request[20 + 4 + 32];
    int peer;
    uint8_t mapping[6]; // XOR-MAPPED-ADDRESS, fixed IPv4 XOR mask
    int received;
} Observer;
static Observer observers[4];
static int count, attempt, configured;
static int64_t next;
static int started_pair, fixed_observers;

static int parse_service(const char *spec, Addr *out) {
    char host[INET_ADDRSTRLEN];
    const char *sep = strchr(spec, ':');
    if (!(sep && sep > spec && (size_t)(sep - spec) < sizeof host && sep[1] &&
              strspn(sep + 1, "0123456789") == strlen(sep + 1))) return 0;
    memcpy(host, spec, sep - spec);
    host[sep - spec] = 0;
    long portnum = strtol(sep + 1, NULL, 10);
    Addr a = {0};
    a.v4.sin_family = AF_INET;
    if (!(portnum > 0 && portnum <= 65535 && inet_pton(AF_INET, host, &a.v4.sin_addr) == 1 &&
              valid_address(&a))) return 0;
    *port(&a) = htons(portnum);
    *out = a;
    return 1;
}
static void add_observer(Addr a) {
    for (int i = 0; i < count; i++)
        if (equal(&a, &observers[i].server))
            return;
    CHECK(count < 4, "use at most four STUN observers");
    observers[count++] = (Observer){.server = a};
    configured = count;
}
void stun_add(const char *spec) {
    Addr a;
    CHECK(parse_service(spec, &a), "invalid STUN address");
    add_observer(a);
    fixed_observers = configured;
}

// Two independent providers suffice to tolerate a single outage.
// Each name resolves on its own thread, so slow DNS never delays the tunnel.
// A failed name tries again until both kinds of service are known.
enum { PROVIDERS = 2, NAMES = 4 + PROVIDERS, GRACE_MS = 2000 };
static Addr brokers[PROVIDERS], discovery[4];
static int initialized, nbrokers, nservers;
typedef struct {
    char host[256];
    int port, broker, preset;
    enum { PENDING, FAILED, FOUND } state;
    Addr addr;
} Name;
static Name names[NAMES];
static int nnames, settled;
static int64_t usable; // when both kinds were first known
static pthread_mutex_t resolved = PTHREAD_MUTEX_INITIALIZER;
// A proxy can synthesize 198.18.0.0/15 for DNS names. STUN through one
// would report the proxy's own mapping, which is no address of ours.
static int synthetic(const Addr *a) {
    return (ntohl(a->v4.sin_addr.s_addr) & 0xfffe0000u) == 0xc6120000u;
}
static int preset_address(Addr *a) { return public_ipv4(a) && !synthetic(a); }
// A broker only passes sealed hints over TCP, so the proxy may carry it when
// the name has no real address. Without a proxy on the way it fails to connect.
static int select_service(const struct addrinfo *res, int preset, int broker, Addr *out) {
    Addr proxied = {0};
    for (; res; res = res->ai_next) {
        out->v4 = *(const struct sockaddr_in *)res->ai_addr;
        if (!preset) return valid_address(out);
        if (preset_address(out)) return 1;
        if (broker && !proxied.sa.sa_family && synthetic(out)) proxied = *out;
    }
    if (proxied.sa.sa_family) *out = proxied;
    return proxied.sa.sa_family != 0;
}
static void *resolver(void *arg) {
    Name *n = arg;
    for (;;) {
        struct addrinfo hint = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *res;
        Addr a = {0};
        int found = !getaddrinfo(n->host, NULL, &hint, &res);
        if (found) {
            found = select_service(res, n->preset, n->broker, &a);
            freeaddrinfo(res);
            if (found) *port(&a) = htons(n->port);
        }
        pthread_mutex_lock(&resolved);
        if (found) n->addr = a;
        n->state = found ? FOUND : FAILED;
        int done = found || settled;
        pthread_mutex_unlock(&resolved);
        if (done) return NULL;
        sleep(PATH_LEASE_MS / 1000);
    }
}
static void add_names(const char *list, int broker, int cap, int preset) {
    for (int n = 0; *list && n < cap;) {
        size_t len = strcspn(list, ",");
        Name *e = names + nnames;
        *e = (Name){.broker = broker, .preset = preset};
        if (!len || len >= sizeof e->host) break;
        memcpy(e->host, list, len);
        list += len;
        if (*list) list++;
        if (parse_service(e->host, &e->addr)) {
            if (preset && !preset_address(&e->addr)) continue;
            e->state = FOUND;
        } else {
            char *sep = strrchr(e->host, ':');
            if (!sep || sep == e->host || !sep[1] || strspn(sep+1, "0123456789") != strlen(sep+1)) continue;
            *sep++ = 0;
            long portnum = strtol(sep, NULL, 10);
            if (portnum < 1 || portnum > 65535) continue;
            e->port = portnum;
        }
        nnames++, n++;
    }
}
static void keep(Addr *out, int *n, Addr *a) {
    for (int i = 0; i < *n; i++)
        if (equal(&out[i], a)) return;
    out[(*n)++] = *a;
}
// 0 while names are pending, otherwise 1 with the known services stored
static int collect(void) {
    pthread_mutex_lock(&resolved);
    int pending = 0, kinds = 0;
    for (int i = 0; i < nnames; i++) {
        pending += names[i].state == PENDING;
        if (names[i].state == FOUND) kinds |= 1 << names[i].broker;
    }
    if (kinds == 3 && !usable) usable = millis();
    int ready = !pending || (kinds == 3 && millis() >= usable + GRACE_MS);
    if (ready) {
        nservers = nbrokers = 0;
        for (int i = 0; i < nnames; i++)
            if (names[i].state == FOUND)
                names[i].broker ? keep(brokers, &nbrokers, &names[i].addr) : keep(discovery, &nservers, &names[i].addr);
        settled = kinds == 3;
    }
    pthread_mutex_unlock(&resolved);
    return ready;
}
static void report_services(void) {
    fprintf(stderr, "Discovery endpoints: %d STUN, %d encrypted address channels\n", nservers, nbrokers);
}
static int public_targets(Addr *out, int cap, Addr *list, int length) {
    int used = 0;
    for (int i = 0; i < length && used < cap; i++) {
        if (!preset_address(&list[i])) continue;
        int j = 0;
        while (j < used && !same_ip(out + j, list + i)) j++;
        if (j == used) out[used++] = list[i];
    }
    return used;
}
int exit_observers(Addr *out, int cap) { return public_targets(out, cap, discovery, nservers); }
int exit_brokers(Addr *out, int cap) { return public_targets(out, cap, brokers, nbrokers); }
// A broker alone can carry a peer's address and our acknowledgement.
static int discovery_refresh(void) {
    if (!nnames || settled || !collect() || !nbrokers) return 0;
    report_services();
    return 1;
}
// WAIT: enrollment needs the services at once. A tunnel starts without them.
void discovery_init(int wait, int presets) {
    if (initialized) {
        // A phone keeps one process. Names that failed while offline may be known by now.
        if (wait) discovery_refresh();
        return;
    }
    initialized = 1;
    // An environment list replaces a preset, an empty one disables it.
    const char *stun = getenv("AXIS_INVITE_STUN"), *mqtt = getenv("AXIS_HINT_MQTT");
    const char *off = presets ? NULL : "";
    add_names(stun ? stun : off ? off : "stun.cloudflare.com:3478,stun.l.google.com:19302,"
                                        "stun.miwifi.com:3478,stun.chat.bilibili.com:3478", 0, 4, !stun && !off);
    add_names(mqtt ? mqtt : off ? off : CONNECT_DEFAULT_BROKERS, 1, PROVIDERS, !mqtt && !off);
    for (int i = 0; i < nnames; i++) {
        pthread_t t;
        if (names[i].state == FOUND) continue;
        if (pthread_create(&t, NULL, resolver, names + i)) {
            pthread_mutex_lock(&resolved);
            names[i].state = FAILED;
            pthread_mutex_unlock(&resolved);
        } else pthread_detach(t);
    }
    if (!wait || !nnames) return;
    while (!collect()) usleep(20000);
    report_services();
}
#include "signal_path.h"
static unsigned word(const uint8_t *b) { return (b[0] << 8) | b[1]; }
int stun_receive(Addr *a, const uint8_t *b, size_t n) {
    // Binding requests between peers carry a pair tag in a padding attribute.
    // Never expose an open responder. Require the verified outer tuple too.
    if (n == sizeof observers[0].request &&
        !memcmp(b, (uint8_t[]){0,1,0,36,0x21,0x12,0xa4,0x42}, 8) &&
        !memcmp(b + 20, (uint8_t[]){0,0x26,0,32}, 4)) {
        for (int i = 0; i < npeers; i++) {
            Addr seen;
            if (i == self || !observed_peer(i, 0, &seen) || !equal(a, &seen) ||
                !valid_tag(b + 24, i, b, 24)) continue;
            uint8_t r[32] = {1,1,0,12};
            memcpy(r + 4, b + 4, 16);
            r[21] = 32;
            r[23] = 8;
            r[25] = 1;
            memcpy(r + 26, port(a), 2);
            memcpy(r + 28, ipbytes(a), 4);
            for (int j = 0; j < 6; j++) r[26+j] ^= b[j < 2 ? 4+j : 2+j];
            send_udp(0, a, r, sizeof r);
            break;
        }
        return 1;
    }
    if (!attempt || n < 20 || word(b) != 0x101)
        return 0;
    for (int i = 0; i < count; i++) {
        Observer *o = observers + i;
        if (o->received || !equal(a, &o->server) || memcmp(b + 4, o->request + 4, 16))
            continue;
        if (word(b + 2) != n - 20 || n % 4)
            return 1;
        const uint8_t *result = NULL;
        for (size_t off = 20; off < n;) {
            unsigned kind = word(b + off), len = word(b + off + 2);
            off += 4;
            if (len > n - off)
                return 1;
            if (kind == 32) {
                if (result || len != 8 || word(b + off) != 1 || word(b + off + 2) == 0x2112)
                    return 1;
                result = b + off + 2;
            }
            off += (len + 3) & ~3u;
        }
        if (result) {
            memcpy(o->mapping, result, 6);
            o->received = 1;
        }
        return 1;
    }
    return 0;
}
static void report(void) {
    int hits = 0, unique = 0, state[2] = {0};
    const char *labels[] = {"unknown", "stable", "changed"};
    for (int i = 0; i < count; i++) {
        Observer *a = observers + i;
        if (!a->received)
            continue;
        hits++;
        int fresh = 1;
        for (int j = 0; j < i; j++) {
            Observer *b = observers + j;
            if (!b->received)
                continue;
            int different = memcmp(a->mapping, b->mapping, 6) != 0;
            if (!different)
                fresh = 0;
            int ip = same_ip(&a->server, &b->server);
            if (ip != (*port(&a->server) == *port(&b->server)) && state[ip] < 2)
                state[ip] = 1 + different;
        }
        unique += fresh;
    }
    printf("STUN %d responses, %d missing, %d distinct mappings, address %s, port %s\n", hits,
           count - hits, unique, labels[state[0]], labels[state[1]]);
}
void stun_reset(void) {
    signal_stop();
    configured = fixed_observers;
    started_pair = 0;
    attempt = 0;
    next = 0;
    count = configured;
}
static void binding_request(Observer *o) {
    memcpy(o->request, (uint8_t[]){0,1,0,0,0x21,0x12,0xa4,0x42}, 8);
    randombytes(o->request + 8, 12);
}
void stun_tick(void) {
    if (now < next) return;
    if (!attempt) {
        count = configured;
        for (int i = 0; i < npeers && (size_t)count < sizeof observers / sizeof *observers; i++) {
            Addr a;
            if (i == self || !observed_peer(i, 0, &a)) continue;
            observers[count++] = (Observer){.server = a, .peer = i + 1};
        }
    }
    if (!count) return;
    int sent = 0;
    for (int i = 0; i < count; i++) {
        Observer *o = observers + i;
        if (!attempt) {
            binding_request(o);
            if (o->peer) {
                o->request[3] = 36;
                memcpy(o->request + 20, (uint8_t[]){0,0x26,0,32}, 4);
                tag(o->request + 24, o->peer - 1, o->request, 24);
            }
            o->received = 0;
        }
        if (!o->received && attempt < 3) {
            send_udp(0, &o->server, o->request, o->peer ? sizeof o->request : 20);
            sent++;
        }
    }
    if (sent) {
        next = now + (500 << attempt);
        attempt++;
    } else {
        report();
        attempt = 0;
        next = now + 30000;
    }
}

// Enrollment runs before transport startup. Reuse the observer table,
// transaction checks and XOR-MAPPED-ADDRESS parser, then relinquish it.
void refresh_mapping(int fd) {
    for (int i = 0; i < count; i++) {
        Observer *o = observers + i;
        if (o->received && attempt) continue;
        binding_request(o);
        sendto(fd, (const char *)o->request, 20, 0, &o->server.sa, addrsize(0));
    }
}
// Names can resolve after peers already took places. The services replace those
// peers, which return in the next round, and never exceed the table.
static void load_observers(void) {
    count = configured;
    attempt = 0; // a new round, each observer needs its own request
    next = 0;
    for (int i = 0; i < nservers && (size_t)count < sizeof observers / sizeof *observers; i++) add_observer(discovery[i]);
}
// The address of our own uplink, so no NAT stands in front of it.
static int untranslated(const uint8_t ip[4]) {
    Hints own;
    gather_hints(&own);
    return !memcmp(own.v4, ip, 4);
}
// Preset DNS only admits public addresses. Never export a LAN hint to a
// public or mixed set of brokers. Tickets keep their public-only format.
static int private_exchange(void) {
    if (!nbrokers) return 0;
    for (int i = 0; i < nbrokers; i++)
        if (!private_v4(ntohl(brokers[i].v4.sin_addr.s_addr))) return 0;
    return 1;
}
static int consensus(int fd, uint8_t endpoint[6], int report_result) {
    // Policy routing can produce two consistent answers for different exits,
    // and a proxy on this device a second port on the same one. Only break a
    // tie on a unique port-preserving hint: across IPs, or on our own address.
    // Otherwise a strict majority wins: rules that send one service through a
    // proxy must not hide the endpoint every other service agrees on.
    Addr local = {0};
    socklen_t len = sizeof local;
    int bound = getsockname(fd, &local.sa, &len) ? 0 : ntohs(*port(&local));
    int found = 0, changed = 0, split = 0, preserved = 0, votes = 0;
    uint8_t preferred[6] = {0}, seen[sizeof observers / sizeof *observers][6], common[6] = {0};
    for (int i = 0; i < count; i++) {
        Observer *o = observers + i;
        if (o->peer || !o->received) continue;
        uint8_t value[6];
        for (int j = 0; j < 6; j++) value[j] = o->mapping[j] ^ o->request[j < 2 ? 4+j : 2+j];
        Addr a = {.v4.sin_family = AF_INET};
        memcpy(ipbytes(&a), value + 2, 4);
        if (word(value) < 1024) continue;
        if (!public_ipv4(&a) && (report_result || !private_exchange() ||
            !private_v4(ntohl(o->server.v4.sin_addr.s_addr)) ||
            !private_v4(ntohl(a.v4.sin_addr.s_addr)) || word(value) != (unsigned)bound ||
            !untranslated(value+2))) continue;
        if (found) {
            changed |= memcmp(endpoint, value, 6) != 0;
            split |= memcmp(endpoint+2, value+2, 4) != 0;
        } else memcpy(endpoint, value, 6);
        int same = 1;
        for (int j = 0; j < found; j++) same += !memcmp(seen[j], value, 6);
        memcpy(seen[found], value, 6);
        if (same > votes) { votes = same; memcpy(common, value, 6); }
        if (word(value) == (unsigned)bound) {
            if (!preserved) { memcpy(preferred, value, 6); preserved = 1; }
            else if (memcmp(preferred, value, 6)) preserved = 2;
        }
        found++;
    }
    if (report_result) fprintf(stderr, "Invitation STUN: %d/%d usable, %s\n", found, count,
            changed ? "mapping differs" : found > 1 ? "matching observations" :
            found ? "single observation" : "no public candidate");
    if (changed && preserved == 1 && (split || untranslated(preferred + 2))) {
        memcpy(endpoint, preferred, 6);
        if (report_result) fprintf(stderr, "Multiple exits, testing port-preserving candidate\n");
        return 1;
    }
    if (changed && votes * 2 > found) {
        memcpy(endpoint, common, 6);
        if (report_result) fprintf(stderr, "Most observers agree, testing their candidate\n");
        return 1;
    }
    if (changed || !found) memset(endpoint, 0, 6);
    return found && !changed;
}
int invite_mapping(int fd, uint8_t endpoint[6]) {
    if (fd < 0) return 0;
    count = configured = 0;
    load_observers();
    if (!count) return 0;
    int hits = 0;
    // Same initial RTO as stun_tick. Bound startup to one retransmission.
    for (attempt = 1; attempt <= 2 && hits < count; attempt++) {
        refresh_mapping(fd);
        int64_t end = millis() + 500;
        while (hits < count) {
            struct pollfd p = {fd, POLLIN, 0};
            int left = end - millis();
            if (left <= 0 || poll(&p, 1, left) <= 0) break;
            Addr src = {0};
            socklen_t size = sizeof src;
            uint8_t raw[1233];
            int n = recvfrom(fd, (char *)raw, sizeof raw, 0, &src.sa, &size);
            if (n <= 0 || n == sizeof raw || !stun_receive(&src, raw, n)) continue;
            hits = 0;
            for (int i = 0; i < count; i++) hits += observers[i].received;
        }
    }
    attempt = configured = 0;
    return consensus(fd, endpoint, 1);
}


// After a network change, restart the encrypted address exchange while a peer stays unreachable.
// Both ends must listen at once, so leave no pause longer than the caller's lease.
void signal_retry(void) {
    if (started_pair != 1 || !nbrokers) return;
    // The retry tick runs before channel_tick closes expired sockets. Check
    // their deadlines here or two consecutive windows lose a whole lease.
    for (int i = 0; i < channels; i++)
        if (channel[i].fd >= 0 && now < channel[i].end) return;
    stun_reset();
}
void signal_paths(int moved) {
    if (npeers < 2 || udp[0] < 0) return;
    if (started_pair == 2 && discovery_refresh()) started_pair = 0; // skipped before the names resolved
    if (!started_pair) {
        started_pair = 1;
        if (!nservers) discovery_refresh();
        if (!nbrokers) { started_pair = 2; return; }
        // Neighbors in the shared order agree on the same edges. Bound
        // public subscriptions independently of the number of peers.
        int n = npeers;
        // Pair opposite peers on even rings, covering every pair
        // among four when one goes offline.
        int offsets[] = {1, n - 1, n / 2};
        int edges = n == 2 ? 1 : n % 2 ? 2 : 3;
        for (int side = 0; side < edges; side++) {
            int peer = (self + offsets[side]) % n;
            Addr verified;
            if (!moved && observed_peer(peer, 0, &verified)) continue;
            start_channels(peer, peers[peer].secret, self > peer, now + 2 * PATH_LEASE_MS, 0);
        }
        if (signal_active()) load_observers();
    }
    if (!signal_active()) return;
    HintMessage msg = {0}, other;
    // Wait for the full observation round only before offering our address.
    int complete = configured > 0;
    for (int i = 0; i < configured; i++) complete &= observers[i].received;
    int ready = !configured || complete || (!attempt && next);
    // Without an endpoint of our own, still answer: the peer's hint counts
    // only after it echoes our challenge, and its address may suffice for both.
    int mapped = 0;
    for (int i = 0; i < channels; i++) {
        Channel *c = &channel[i];
        // If the peer supplied an address, echo immediately. Otherwise
        // our own hint may be the only one. An early empty answer would
        // consume the only response accepted by an older client.
        int reply = c->reply == HAS_ADDRESS && !c->publish;
        int publish = (ready || reply) && c->state == 2 && !c->size && now >= c->publish;
        if (publish && ready && !mapped) {
            if (configured) consensus(udp[0], msg.mapped, 0);
            mapping_hint(msg.mapped);
            mapped = 1;
        }
        if (!channel_tick(c, publish ? &msg : NULL, &other)) continue;
        int peer = c->peer;
        Addr a = {.v4.sin_family = AF_INET};
        memcpy(ipbytes(&a), other.mapped + 2, 4);
        int lan = private_exchange() && private_v4(ntohl(a.v4.sin_addr.s_addr)) &&
            word(other.mapped) == peers[peer].port && usable_v4(ipbytes(&a));
        if ((public_ipv4(&a) || lan) && word(other.mapped) >= 1024) {
            uint8_t candidate[6];
            memcpy(candidate, other.mapped + 2, 4);
            memcpy(candidate + 4, other.mapped, 2);
            connect_suggest(peer, 0, candidate, 0);
        }
    }
    if (!signal_active()) {
        signal_stop();
        count = configured = fixed_observers;
        attempt = 0;
        next = 0;
    }
}
