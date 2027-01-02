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
static Observer observers[OBSERVERS];
static int count, attempt, configured;
static int64_t next;
static int started_pair, fixed_observers;
static int64_t round_end;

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
    CHECK(count < OBSERVERS, "use at most four STUN observers");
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
// Each lookup has its own thread, so slow DNS never delays the tunnel. Every exchange takes the
// services known by then and asks for the missing ones again: a program that starts before its
// network, or a name that answers late, must not decide which services serve it for good.
enum { PROVIDERS = 2, NAMES = OBSERVERS + PROVIDERS + 1, GRACE_MS = 2000 };
enum { STUN, BROKER, TCP_STUN }; // the last is asked only where UDP gets no answer
static Addr brokers[PROVIDERS], discovery[OBSERVERS];
static int silent; // our network drops UDP: a whole round of questions got no answer, and a broker did
static int initialized, nbrokers, nservers;
typedef struct {
    char host[256];
    int port, broker, preset; // no port: the user gave an address
    int asking, known, doubted; // doubted: nobody answered at this address
    Addr addr;
    uint8_t real[4]; // the last address that no proxy made up
} Name;
static Name names[NAMES];
static int nnames, learned;
_Static_assert(NAMES <= SERVICE_NAMES, "room for every service");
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
#if defined(__APPLE__) && !defined(CONNECT_TEST_LOOKUP)
#include "outer_dns.h"
#endif
static int resolve(const Name *n, Addr *a) {
#if defined(__APPLE__) && !defined(CONNECT_TEST_LOOKUP)
    int asked = outer_lookup(n, a);
    if (asked) return asked > 0;
#endif
    struct addrinfo hint = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *res;
    if (getaddrinfo(n->host, NULL, &hint, &res)) return 0;
    int found = select_service(res, n->preset, n->broker, a);
    freeaddrinfo(res);
    return found;
}
int tcp_observer(Addr *out) {
    int found = 0;
    pthread_mutex_lock(&resolved);
    for (int i = 0; i < nnames; i++) if (names[i].broker == TCP_STUN && names[i].known) *out = names[i].addr, found = 1;
    pthread_mutex_unlock(&resolved);
    return found;
}
static void *resolver(void *arg) {
    Name *n = arg;
    Addr a = {0};
    int found = resolve(n, &a);
    *port(&a) = htons(n->port);
    pthread_mutex_lock(&resolved);
    // While an exit is up its proxy may answer. That address ends with the exit, which is when
    // the real one is needed.
    if (found && !(n->known && !n->doubted && synthetic(&a) && !synthetic(&n->addr))) {
        n->addr = a;
        n->known = 1;
        n->doubted = 0;
    }
    if (found && !synthetic(&a) && memcmp(n->real, ipbytes(&a), 4)) memcpy(n->real, ipbytes(&a), 4), learned = 1;
    n->asking = 0;
    pthread_mutex_unlock(&resolved);
    return NULL;
}
// A proxy's addresses mean something only on its own network.
static void use_real(Name *n) {
    static const uint8_t none[4];
    n->known = memcmp(n->real, none, 4) != 0;
    n->addr = (Addr){.v4.sin_family = AF_INET};
    memcpy(ipbytes(&n->addr), n->real, 4);
    *port(&n->addr) = htons(n->port);
}
static void forget_synthetic(void) {
    pthread_mutex_lock(&resolved);
    for (int i = 0; i < nnames; i++)
        if (names[i].port && names[i].known && synthetic(&names[i].addr)) use_real(names + i);
    pthread_mutex_unlock(&resolved);
}
static void service_id(uint8_t id[32], const Name *n) {
    char text[sizeof n->host + 8];
    int size = snprintf(text, sizeof text, "%s:%d", n->host, n->port);
    axis_sha3(id, (const uint8_t *)text, size);
}
int discovery_export(ServiceAddress out[SERVICE_NAMES]) {
    int n = 0;
    pthread_mutex_lock(&resolved);
    for (int i = 0; learned && i < nnames; i++) {
        static const uint8_t none[4];
        if (!names[i].port || !memcmp(names[i].real, none, 4)) continue;
        service_id(out[n].id, names + i);
        memcpy(out[n++].v4, names[i].real, 4);
    }
    learned = 0;
    pthread_mutex_unlock(&resolved);
    return n;
}
void discovery_import(const ServiceAddress *in, int count) {
    pthread_mutex_lock(&resolved);
    for (int i = 0; i < nnames; i++) {
        uint8_t id[32];
        static const uint8_t none[4];
        if (!names[i].port || memcmp(names[i].real, none, 4)) continue;
        service_id(id, names + i);
        for (int k = 0; k < count; k++) {
            if (memcmp(id, in[k].id, 32)) continue;
            memcpy(names[i].real, in[k].v4, 4);
            if (!names[i].known) use_real(names + i); // until a lookup knows better
        }
    }
    pthread_mutex_unlock(&resolved);
}
static void look_up(int all) {
    for (int i = 0; i < nnames; i++) {
        Name *n = names + i;
        pthread_t t;
        pthread_mutex_lock(&resolved);
        int ask = n->port && !n->asking && (all || !n->known) && (n->broker != TCP_STUN || silent);
        if (ask) n->asking = 1;
        pthread_mutex_unlock(&resolved);
        if (!ask) continue;
        if (!pthread_create(&t, NULL, resolver, n)) { pthread_detach(t); continue; }
        pthread_mutex_lock(&resolved);
        n->asking = 0;
        pthread_mutex_unlock(&resolved);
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
            e->known = 1;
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
        pending += names[i].asking && !names[i].known;
        if (names[i].known) kinds |= 1 << names[i].broker;
    }
    kinds &= 1 << STUN | 1 << BROKER;
    if (kinds == 3 && !usable) usable = millis();
    int ready = !pending || (kinds == 3 && millis() >= usable + GRACE_MS);
    if (ready) {
        nservers = nbrokers = 0;
        for (int i = 0; i < nnames; i++)
            if (names[i].known && names[i].broker != TCP_STUN)
                names[i].broker ? keep(brokers, &nbrokers, &names[i].addr) : keep(discovery, &nservers, &names[i].addr);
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
// A broker alone can carry a peer's address and our acknowledgement.
static int discovery_refresh(void) {
    int stun = nservers, bus = nbrokers;
    if (!nnames || !collect()) return 0;
    if (nservers != stun || nbrokers != bus) report_services();
    return nbrokers > 0;
}
// Adopt late answers here too. Asking again would be traffic through the exit under check.
int exit_observers(Addr *out, int cap) { discovery_refresh(); return public_targets(out, cap, discovery, nservers); }
int exit_brokers(Addr *out, int cap) { return public_targets(out, cap, brokers, nbrokers); }
// WAIT: enrollment needs the services at once. A tunnel starts without them.
void discovery_init(int wait, int presets) {
    if (!initialized) {
        initialized = 1;
        // An environment list replaces a preset, an empty one disables it.
        const char *stun = getenv("AXIS_INVITE_STUN"), *mqtt = getenv("AXIS_HINT_MQTT");
        const char *off = presets ? NULL : "";
        add_names(stun ? stun : off ? off : "stun.cloudflare.com:3478,stun.l.google.com:19302,"
                                            "stun.miwifi.com:3478,stun.chat.bilibili.com:3478", 0, OBSERVERS, !stun && !off);
        add_names(mqtt ? mqtt : off ? off : CONNECT_DEFAULT_BROKERS, 1, PROVIDERS, !mqtt && !off);
        const char *tcp = getenv("AXIS_TCP_STUN");
        add_names(tcp ? tcp : off ? off : stun ? "" : CONNECT_TCP_STUN, TCP_STUN, 1, !tcp && !off);
    }
    look_up(0); // a phone keeps one process, which may have started offline
    if (!wait || !nnames) return;
    while (!collect()) usleep(20000);
    report_services();
}
enum { OWN = OBSERVERS }; // addresses of ours per offer, one per observer
#include "signal_path.h"
static unsigned word(const uint8_t *b) { return (b[0] << 8) | b[1]; }
// The one IPv4 XOR-MAPPED-ADDRESS of a well-formed answer, still masked: port, then address.
static const uint8_t *mapped_address(const uint8_t *b, size_t n) {
    const uint8_t *result = NULL;
    if (word(b + 2) != n - 20 || n % 4) return NULL;
    for (size_t off = 20; off < n;) {
        unsigned kind = word(b + off), len = word(b + off + 2);
        off += 4;
        if (len > n - off) return NULL;
        if (kind == 32) {
            if (result || len != 8 || word(b + off) != 1 || word(b + off + 2) == 0x2112) return NULL;
            result = b + off + 2;
        }
        off += (len + 3) & ~3u;
    }
    return result;
}
// A question from a socket of the caller's own, and its answer as address, then port.
void stun_question(uint8_t request[20]) {
    memcpy(request, (uint8_t[]){0,1,0,0,0x21,0x12,0xa4,0x42}, 8);
    randombytes(request + 8, 12);
}
int stun_answer(const uint8_t request[20], const uint8_t *b, size_t n, uint8_t out[6]) {
    if (n < 20 || word(b) != 0x101 || memcmp(b + 4, request + 4, 16)) return 0;
    const uint8_t *r = mapped_address(b, n);
    if (!r) return 0;
    for (int j = 0; j < 4; j++) out[j] = r[2+j] ^ request[4+j];
    for (int j = 0; j < 2; j++) out[4+j] = r[j] ^ request[4+j];
    return 1;
}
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
        const uint8_t *result = mapped_address(b, n);
        if (result) {
            memcpy(o->mapping, result, 6);
            o->received = 1;
            if (!o->peer) answered |= STUN_ANSWERED, silent = 0;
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
    if (configured) silent = !hits;
    printf("STUN %d responses, %d missing, %d distinct mappings, address %s, port %s\n", hits,
           count - hits, unique, labels[state[0]], labels[state[1]]);
    if (unique < 2) return;
    // A NAT that changes the mapping by destination: how it does decides which punching can work.
    for (int i = 0; i < count; i++) {
        Observer *o = observers + i;
        if (!o->received) continue;
        uint8_t v[6], *s = ipbytes(&o->server);
        for (int j = 0; j < 6; j++) v[j] = o->mapping[j] ^ o->request[j < 2 ? 4+j : 2+j];
        printf("  %d.%d.%d.%d:%d sees %d.%d.%d.%d:%u\n", s[0], s[1], s[2], s[3], ntohs(*port(&o->server)),
               v[2], v[3], v[4], v[5], word(v));
    }
}
void stun_reset(void) {
    signal_stop();
    configured = fixed_observers;
    started_pair = 0;
    attempt = 0;
    next = 0;
    count = configured;
}
static void binding_request(Observer *o) { stun_question(o->request); }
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
// A provider can keep our port and still pick its public address by destination. Then no observer
// sees the address a member will see, and each one seen is a candidate for the member to try.
static int scattered, counting;
int own_scattered(void) { return scattered; }
// The NAT counts up: two of our ports, given at the same moment on one address, are neighbors. Four
// random ports look like that once in 170 rounds, which costs a few useless appointments.
int own_counting(void) { return scattered && counting; }
enum { NEIGHBORS = 32 };
static int own_endpoints(HintMessage *out) {
    Addr local = {0};
    socklen_t len = sizeof local;
    int n = consensus(udp[0], out[0].mapped, 0);
    unsigned same = n ? word(out[0].mapped) : getsockname(udp[0], &local.sa, &len) ? 0 : ntohs(*port(&local));
    for (int i = 0; i < count && n < OWN; i++) {
        Observer *o = observers + i;
        if (o->peer || !o->received) continue;
        uint8_t value[6];
        for (int j = 0; j < 6; j++) value[j] = o->mapping[j] ^ o->request[j < 2 ? 4+j : 2+j];
        Addr seen = {.v4.sin_family = AF_INET};
        memcpy(ipbytes(&seen), value + 2, 4);
        int fresh = word(value) == same && public_ipv4(&seen);
        for (int j = 0; j < n; j++) fresh &= memcmp(out[j].mapped, value, 6) != 0;
        if (fresh) memcpy(out[n++].mapped, value, 6);
    }
    // No port survives: offer the addresses alone, for a member that keeps its own port to search.
    int replies = 0;
    for (int i = 0; i < count; i++) replies += !observers[i].peer && observers[i].received;
    scattered = !n && replies > 1;
    for (int i = 0; scattered && i < count; i++)
        for (int k = 0; k < i; k++) {
            Observer *a = observers + i, *b = observers + k;
            if (a->peer || b->peer || !a->received || !b->received) continue;
            uint8_t x[6], y[6];
            for (int j = 0; j < 6; j++) {
                x[j] = a->mapping[j] ^ a->request[j < 2 ? 4+j : 2+j];
                y[j] = b->mapping[j] ^ b->request[j < 2 ? 4+j : 2+j];
            }
            int apart = (int)word(x) - (int)word(y);
            counting |= !memcmp(x + 2, y + 2, 4) && apart && apart <= NEIGHBORS && apart >= -NEIGHBORS;
        }
    for (int i = 0; scattered && i < count && n < OWN; i++) {
        Observer *o = observers + i;
        if (o->peer || !o->received) continue;
        uint8_t value[6] = {0};
        for (int j = 2; j < 6; j++) value[j] = o->mapping[j] ^ o->request[2+j];
        Addr seen = {.v4.sin_family = AF_INET};
        memcpy(ipbytes(&seen), value + 2, 4);
        int fresh = public_ipv4(&seen);
        for (int j = 0; j < n; j++) fresh &= memcmp(out[j].mapped, value, 6) != 0;
        if (fresh) memcpy(out[n++].mapped, value, 6);
    }
    static uint8_t shown[OWN][6];
    uint8_t current[OWN][6] = {0};
    for (int i = 0; i < n; i++) memcpy(current[i], out[i].mapped, 6);
    if (memcmp(shown, current, sizeof shown)) {
        memcpy(shown, current, sizeof shown);
        fprintf(stderr, "Offering %d public addresses:", n);
        for (int i = 0; i < n; i++)
            fprintf(stderr, " %d.%d.%d.%d:%u", current[i][2], current[i][3], current[i][4], current[i][5], word(current[i]));
        fputc('\n', stderr);
    }
    return n;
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
    if (!started_pair || !nnames) return;
    look_up(0); // so the next exchange has the services this one missed
    // The retry tick runs before expire_channels. Check the deadlines
    // here or two consecutive windows lose a whole lease.
    for (int i = 0; i < channels; i++)
        if (channel[i].open && now < channel[i].end) return;
    stun_reset();
}
static void doubt_brokers(void) {
    pthread_mutex_lock(&resolved);
    for (int i = 0; i < nnames; i++) names[i].doubted |= names[i].broker == BROKER;
    pthread_mutex_unlock(&resolved);
}
// Speak to this member on the next tick.
void signal_hurry(int i) {
    for (int k = 0; k < channels; k++) if (channel[k].peer == i) channel[k].publish = 0;
}
// Why a member without a path has none, as far as the last exchange showed.
const char *signal_reason(int i) {
    if (!nnames) return "public discovery is off";
    if (!nbrokers) return "no address exchange service is known yet";
    if (!(answered & BROKER_ANSWERED)) return "no address exchange service answers";
    if (met[i] == SILENT) return "it has not joined the address exchange";
    if (!(answered & STUN_ANSWERED)) return "no service shows this device its public address";
    if (scattered && met[i] == LOCATED && !connect_keeps_port(i)) return "both networks change ports by destination, and one at random";
    return met[i] == PRESENT ? "it offers no usable public address" : "addresses are exchanged, path checks get no answer";
}
void signal_paths(int moved) {
    if (npeers < 2 || udp[0] < 0) return;
    if (started_pair == 2 && discovery_refresh()) started_pair = 0; // skipped before the names resolved
    if (!started_pair) {
        started_pair = 1;
        if (moved) forget_synthetic(), counting = 0;
        discovery_refresh();
        // Known addresses can be out of date after a move or when they fell silent.
        if (nbrokers && round_end && !(answered & BROKER_ANSWERED)) doubt_brokers();
        if (moved || (nbrokers && answered != (BROKER_ANSWERED | STUN_ANSWERED))) look_up(1);
        if (!nbrokers) { started_pair = 2; return; }
        answered = 0;
        memset(met, SILENT, sizeof met);
        announcing = moved;
        round_end = now + 2 * PATH_LEASE_MS;
        start_buses();
        for (int peer = 0; peer < npeers; peer++) {
            if (peer == self) continue;
            start_channels(peer, peers[peer].secret, self > peer, round_end, 0);
        }
        if (signal_active()) load_observers();
    }
    if (!signal_active()) return;
    HintMessage msg[OWN] = {0}, other;
    // Wait for the full observation round only before offering our address.
    int complete = configured > 0;
    for (int i = 0; i < configured; i++) complete &= observers[i].received;
    // Two answers describe our NAT. Do not wait through every retry for a service that is down.
    int replies = 0;
    for (int i = 0; i < configured; i++) replies += observers[i].received;
    int ready = !configured || complete || (!attempt && next) || (replies > 1 && attempt > 1);
    // Without an endpoint of our own, still answer: the peer's hint counts
    // only after it echoes our challenge, and its address may suffice for both.
    int mapped = 0, offers = 1;
    expire_channels();
    for (int i = 0; i < channels; i++) {
        Channel *c = &channel[i];
        // If the peer supplied an address, echo immediately. Otherwise
        // our own hint may be the only one. An early empty answer would
        // consume the only response accepted by an older client.
        int reply = c->reply == HAS_ADDRESS && !c->publish;
        if (ready && c->blank) c->publish = c->blank = 0; // now we know it
        if (!(ready || reply) || !channel_due(c)) continue;
        if (c->peer >= 0 && silent && !connect_reachable(c->peer)) {
            HintMessage plain = {.stamp = {TCP_HINT}};
            look_up(0);
            int known = tcp_address(plain.mapped + 2);
            if (!known) continue; // being asked
            if (known > 0) { channel_publish(c, &plain, 1); continue; }
        }
        if (c->peer >= 0 && dial_port(c->peer)) {
            // It dials every address of ours. The one it has to reach depends on its own.
            HintMessage ours[OWN] = {0};
            int n = configured ? own_endpoints(ours) : 0;
            for (int k = 0; k < n; k++) {
                ours[k].mapped[0] = dial_port(c->peer) >> 8, ours[k].mapped[1] = dial_port(c->peer);
                ours[k].stamp[0] = TCP_HINT;
            }
            if (n) { channel_publish(c, ours, n); continue; }
        }
        if (c->peer >= 0 && c->reply != NO_QUESTION && own_counting() && connect_rtt(c->peer) < 0) {
            // The address first, which says that the port after it is an appointment.
            HintMessage meeting[2] = {0};
            int fixed = appointment(c->peer, meeting[1].mapped);
            if (!fixed) continue; // being measured
            if (fixed > 0) {
                memcpy(meeting[0].mapped + 2, meeting[1].mapped + 2, 4);
                channel_publish(c, meeting, 2);
                continue;
            }
        }
        if (ready && !mapped) {
            if (configured) offers = own_endpoints(msg);
            if (!offers) offers = 1; // an empty answer
            mapping_hint(msg[0].mapped);
            mapped = 1;
        }
        channel_publish(c, msg, offers);
        c->blank = !ready;
    }
    for (int i = 0; i < nbuses;) {
        Channel *c = bus_tick(&buses[i], &other);
        if (!c) { i++; continue; }
        int peer = c->peer;
        Addr a = {.v4.sin_family = AF_INET};
        memcpy(ipbytes(&a), other.mapped + 2, 4);
        if (other.stamp[0] == TCP_HINT) {
            uint8_t endpoint[6];
            memcpy(endpoint, other.mapped + 2, 4);
            memcpy(endpoint + 4, other.mapped, 2);
            if (!public_ipv4(&a)) continue;
            if (word(other.mapped) >= 1024) connect_tcp_offered(peer, endpoint);
            else if (!word(other.mapped)) connect_without_udp(peer, endpoint), signal_hurry(peer);
            continue;
        }
        int lan = private_exchange() && private_v4(ntohl(a.v4.sin_addr.s_addr)) &&
            word(other.mapped) == peers[peer].port && usable_v4(ipbytes(&a));
        if ((public_ipv4(&a) || lan) && word(other.mapped) >= 1024) {
            uint8_t candidate[6];
            memcpy(candidate, other.mapped + 2, 4);
            memcpy(candidate + 4, other.mapped, 2);
            connect_offered(peer, candidate);
        } else if (public_ipv4(&a) && !word(other.mapped)) connect_scattered(peer, other.mapped + 2);
    }
    if (!signal_active()) {
        signal_stop();
        count = configured = fixed_observers;
        attempt = 0;
        next = 0;
        // The next exchange follows without a gap while anyone is missing. Services that failed
        // earlier wait for the ordinary retry.
        for (int i = 0; now >= round_end && i < npeers; i++)
            if (i != self && !connect_reachable(i)) { stun_reset(); break; }
    }
}
