#define _GNU_SOURCE
#include "transport.h"
#include "axis_kif.h"
#ifdef __linux__
#include "../../core/tools/rtnl.h"
#endif
#include <signal.h>
#include <time.h>
char **mesh_argv;
uint16_t tunnel_port;
static const char *userspace; // why this network needs userspace: a reason name from core/tools/conf.h
// The engine's userspace reason, or NULL for the kernel path (D016).
static const char *user_reason(void) {
    if (userspace) return userspace;
    if (getenv("AXIS_MESH_USER")) return getenv("AXIS_MESH_USER");
    return getenv("AXIS_MESH_RECONNECT") ? "no-driver" : NULL;
}
static volatile sig_atomic_t stopping, reload;
#ifdef AXIS_PACKET_FLOW
#include <ifaddrs.h>
void configure_peer(const Card *, int, const char *, int, const char *);
static void network_change(const char *operation, const char *cidr, int local) {
    // apply_members refreshes the entire provider configuration once.
}
#elif defined(_WIN32)
#include "win_control.h"
#else
#include <dirent.h>
#include <sysexits.h>
#include <ifaddrs.h>
#include <limits.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#else
#include <sys/prctl.h>
#endif
#include <sys/un.h>
#include <sys/wait.h>

static int retry;
static char executable[PATH_MAX];
static pid_t engine = -1;
static char device[IFNAMSIZ];
static void stop(int sig) {
    if (sig == SIGHUP && options.watch) reload = 1;
    else stopping = 1;
}
static int alive(void) {
    if (engine <= 0)
        return 0;
    int status;
    pid_t result = waitpid(engine, &status, WNOHANG);
    if (result == engine && WIFEXITED(status) && WEXITSTATUS(status) == EX_TEMPFAIL)
        retry = 1;
    if (result == engine || (result < 0 && errno == ECHILD))
        engine = -1;
    return engine > 0;
}
static void cleanup(void) {
    if (alive()) {
        kill(engine, SIGTERM);
        for (int i = 0; i < 40 && alive(); i++)
            usleep(50000);
        if (alive()) {
            kill(engine, SIGKILL);
            waitpid(engine, NULL, 0);
        }
    }
    // Runs after exit DNS and endpoint pins have been restored. Re-open the
    // signed network and let the normal startup recreate routes and sessions.
    if (!stopping && retry && !getenv("AXIS_MESH_RECONNECT")) {
        fprintf(stderr, "AXIS Mesh: reconnecting in userspace (no-driver)\n");
        if (setenv("AXIS_MESH_RECONNECT", "1", 1)) _exit(1);
        execv(executable, mesh_argv);
        perror("AXIS Mesh restart");
        _exit(1);
    }
}
static int request(const char *dev, const char *msg, const char *expected) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    snprintf(a.sun_path, sizeof a.sun_path, "/var/run/axis/%s.sock", dev);
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0)
        return 0;
    struct timeval tv = {.tv_sec = 2};
#ifdef __APPLE__
    pid_t cred;
#else
    struct ucred cred;
#endif
    socklen_t size = sizeof cred;
    char reply[32768];
    size_t n = 0;
    int ok = 0;
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) ||
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv) ||
        connect(s, (struct sockaddr *)&a, sizeof a) ||
#ifdef __APPLE__
        getsockopt(s, SOL_LOCAL, LOCAL_PEERPID, &cred, &size) || cred != engine)
#else
        getsockopt(s, SOL_SOCKET, SO_PEERCRED, &cred, &size) || cred.pid != engine)
#endif
        goto done;
    if (send(s, msg, strlen(msg), MSG_NOSIGNAL) != (ssize_t)strlen(msg))
        goto done;
    while (n < sizeof reply - 1) {
        ssize_t r = recv(s, reply + n, sizeof reply - 1 - n, 0);
        if (r <= 0)
            break;
        n += r;
        reply[n] = 0;
        if (n >= 9 && !strcmp(reply + n - 9, "errno=0\n\n")) {
            ok = !expected || strstr(reply, expected);
            if (ok && expected) {
                const char *field = strstr(reply, "listen_port=");
                unsigned port;
                ok = field && sscanf(field, "listen_port=%u", &port) == 1 && port && port <= UINT16_MAX;
                if (ok) tunnel_port = htons(port);
            }
            break;
        }
    }
done:
    close(s);
    return ok;
}
static int find_device(const char *pub) {
    DIR *dir = opendir("/var/run/axis");
    if (!dir)
        return 0;
    char expected[128];
    snprintf(expected, sizeof expected, "local_public_key=%s\n", pub);
    struct dirent *e;
    while ((e = readdir(dir))) {
        char *s = e->d_name;
        if (strncmp(s, "axis", 4) && strncmp(s, "utun", 4))
            continue;
        size_t n = 4 + strspn(s + 4, "0123456789");
        if (n <= 4 || n >= sizeof device || strcmp(s + n, ".sock"))
            continue;
        memcpy(device, s, n);
        device[n] = 0;
        if (request(device, "get=1\n\n", expected)) {
            closedir(dir);
            return 1;
        }
    }
    closedir(dir);
    return 0;
}
#ifdef __APPLE__
static int outbound;
#endif
static void launch(const Card *self, const char *priv) {
#ifdef __APPLE__
    uint32_t size = sizeof executable;
    CHECK(!_NSGetExecutablePath(executable, &size), "cannot locate AXIS Mesh");
#else
    strcpy(executable, "/proc/self/exe");
    char sibling[PATH_MAX];
    ssize_t n = readlink(executable, sibling, sizeof sibling - 1);
    CHECK(n > 0 && n < (ssize_t)sizeof sibling - 1, "cannot locate AXIS Mesh");
    sibling[n] = 0;
    char *base = strrchr(sibling, '/') + 1;
    CHECK((size_t)(base - sibling) + sizeof "axis-tun" <= sizeof sibling, "path too long");
    strcpy(base, "axis-tun");
#endif
    int fds[2];
    CHECK(!pipe(fds), "cannot prepare configuration pipe");
    int fd = fds[1];
    CHECK(fd >= 0 &&
              dprintf(fd, "%s %s\n", priv, self->ip) > 0 &&
              !close(fd),
          "cannot prepare tunnel");
    pid_t parent = getpid();
    engine = fork();
    if (engine == 0) {
#ifdef __linux__
        if (prctl(PR_SET_PDEATHSIG, SIGTERM))
            _exit(1);
#endif
#ifdef __APPLE__
        if (outbound && setenv("AXIS_OUTBOUND", "1", 1))
            _exit(1);
#endif
        if (getppid() != parent)
            _exit(1);
        if (dup2(fds[0], STDIN_FILENO) < 0)
            _exit(1);
        if (user_reason() && setenv("AXIS_MESH_USER", user_reason(), 1))
            _exit(1);
#ifdef __linux__
        execl(sibling, "axis-tun", "-R", (char *)0);
#else
        execl(executable, "axis-tun", "-R", (char *)0);
#endif
        _exit(127);
    }
    close(fds[0]);
    int found = 0;
    for (int i = 0; i < 100 && alive() && !stopping; i++) {
        if (find_device(self->key)) {
            found = 1;
            break;
        }
        usleep(50000);
    }

    CHECK(found, "cannot start matching managed AXIS tunnel");
    printf("Started %s at %s/32\n", device, self->ip);
}
static void configure_peer(const Card *c, int index, const char *endpoint, int reset, const char *cidr) {
    char msg[256];
    if (reset) {
        snprintf(msg, sizeof msg, "peer=2\n%s - -\n\n", c->key);
        CHECK(request(device, msg, NULL), "cannot retire old peer session");
    }
    if (!cidr) return;
    char secret[65];
    hex(secret, psk[index], 32);
    snprintf(msg, sizeof msg, "peer=2\n%s %s %s:%s\n\n", c->key, endpoint, cidr, secret);
    axis_wipe(secret, sizeof secret);
    CHECK(request(device, msg, NULL), "cannot install signed peer");
    axis_wipe(msg, sizeof msg);
}
static void network_change(const char *operation, const char *cidr, int local) {
#ifdef __linux__
    int del = !strcmp(operation, "delete");
    CHECK(!rt_set(local ? (del ? RTM_DELADDR : RTM_NEWADDR) : (del ? RTM_DELROUTE : RTM_NEWROUTE),
                  if_nametoindex(device), cidr, NULL), "cannot change peer route");
#else
    pid_t child = fork();
    if (!child) {
        if (local)
            execl("/sbin/ifconfig", "ifconfig", device, "inet", cidr,
                  !strcmp(operation, "add") ? "alias" : "-alias", (char *)0);
        else execl("/sbin/route", "route", "-n", operation, "-net", cidr, "-interface", device, (char *)0);
        _exit(127);
    }
    int status;
    CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status),
          "cannot change peer route");
#endif
}
#endif
static void add_route(const char *cidr) { network_change("add", cidr, 0); }

void enable_pair(int i, const char *endpoint, int reset) {
    const Card *c = network->nodes+i;
    char host[24];
    snprintf(host, sizeof host, "%s/32", c->ip);
    configure_peer(c, i, endpoint, reset, host);
}
int retained(const Policy *a, int i, const Policy *b) {
    for (int j = 0; j < b->count; j++)
        if (!strcmp(a->nodes[i].key, b->nodes[j].key) &&
            !memcmp(&a->nodes[i].auth, &b->nodes[j].auth, sizeof(Public)) &&
            (!managed_group(a) || !memcmp(a->nodes[i].admission, b->nodes[j].admission, 32)) &&
            (directory_group(a) || !strcmp(a->info[i].endpoint, b->info[j].endpoint))) return j;
    return -1;
}
// Identity, not roster order, owns a live slot. Remove revoked peers
// before allowing a new key to claim their former address.
void apply_members(const Policy *old, int me, const Policy *next, int self) {
#ifdef AXIS_PACKET_FLOW
    // A role-only change leaves all member addresses intact.
    extern void flow_refresh(void);
    flow_refresh();
#endif
    char host[24], endpoint[32];
    for (int i = 0; i < old->count; i++) {
        if (i == me) continue;
        int j = retained(old, i, next);
        if (j < 0 && (!directory_group(old) || pair_installed(i))) configure_peer(old->nodes + i, i, "-", 1, NULL);
        if (j < 0 || strcmp(old->nodes[i].ip, next->nodes[j].ip)) {
            snprintf(host, sizeof host, "%s/32", old->nodes[i].ip);
            network_change("delete", host, 0);
        }
    }
    if (strcmp(old->nodes[me].ip, next->nodes[self].ip)) {
        // Linux drops device routes when the last local address disappears.
        snprintf(host, sizeof host, "%s/32", next->nodes[self].ip);
        network_change("add", host, 1);
        snprintf(host, sizeof host, "%s/32", old->nodes[me].ip);
        network_change("delete", host, 1);
    }
    for (int j = 0; j < next->count; j++) {
        if (j == self) continue;
        int i = retained(next, j, old);
        snprintf(host, sizeof host, "%s/32", next->nodes[j].ip);
        snprintf(endpoint, sizeof endpoint, "%s:42100", next->info[j].endpoint);
        if (options.automatic && i >= 0 && !strcmp(old->nodes[i].ip, next->nodes[j].ip) &&
            !memcmp(old->nodes[me].admission, next->nodes[self].admission, 32)) continue;
        const char *target = i < 0 && *endpoint != '-' ? endpoint : "-";
        if (options.automatic && i < 0)
            target = bridge_endpoint(j, *endpoint == '-' ? NULL : next->info[j].endpoint);
        if (!directory_group(next)) configure_peer(next->nodes + j, j, target, 0, host);
        if (i < 0 || strcmp(old->nodes[i].ip, next->nodes[j].ip)) add_route(host);
    }
}

void install(const Card *c, int index, const char *endpoint, const char *allowed) {
    static uint8_t installed[SLOTS];
    char host[24];
    snprintf(host, sizeof host, "%s/32", c->ip);
    configure_peer(c, index, endpoint, installed[index], allowed ? allowed : host);
    if (!installed[index]) add_route(host);
    installed[index] = 1;
}

// AXISLAN4: fixed byte arrays avoid alignment and host byte order on the wire.
typedef struct {
    uint8_t magic[8], role, digest[32], key[32], ip[4], port[2], nonce[32];
} Frame;
typedef struct {
    Frame head;
    uint8_t tail[32 * LIMIT + 1];
} Packet;
_Static_assert(sizeof(Frame) == 111, "AXISLAN4 header");
typedef struct {
    uint8_t instance[16];
    char endpoint[32];
} Peer;
int64_t millis(void) {
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}
// Ask the OS for the source it would use. UDP connect here sends no
// packet. Documentation prefixes keep discovery independent of servers.
void gather_hints(Hints *out) {
    memset(out, 0, sizeof *out);
    for (int f = 0; f < FAMILIES; f++) {
        Addr a = {0};
        a.sa.sa_family = family(f);
        *port(&a) = htons(HUB_PORT);
        inet_pton(family(f), f ? "2001:db8::1" : "192.0.2.1", ipbytes(&a));
        int fd = socket(family(f), SOCK_DGRAM, 0);
        if (fd < 0) continue;
        socklen_t n = addrsize(f);
        if (!connect(fd, &a.sa, n) && !getsockname(fd, &a.sa, &n) && valid_address(&a)) {
            if (!f) memcpy(out->v4, ipbytes(&a), 4);
            else if (!ipv4_only() && (ipbytes(&a)[0] & 0xe0) == 0x20) memcpy(out->v6, ipbytes(&a), 16);
        }
        socket_close(fd);
    }
    // A disconnected LAN has no default route. Use its only usable
    // interface, without guessing between multiple isolated interfaces.
    if (memcmp(out->v4, (uint8_t[4]){0}, 4)) return;
    struct ifaddrs *list;
    if (getifaddrs(&list)) return;
    int count = 0;
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET ||
            !(it->ifa_flags & IFF_UP) || (it->ifa_flags & IFF_LOOPBACK)) continue;
        Addr a = {.v4 = *(struct sockaddr_in *)it->ifa_addr};
        if (!valid_address(&a)) continue;
        memcpy(out->v4, ipbytes(&a), 4);
        count++;
    }
    freeifaddrs(list);
    if (count != 1) memset(out->v4, 0, 4);
}
static int local_ip(const char *iface, struct in_addr *ip, uint32_t *mask) {
    struct ifaddrs *list;
    if (getifaddrs(&list))
        return 0;
    int count = 0;
    for (struct ifaddrs *p = list; p; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || !p->ifa_netmask ||
            strcmp(p->ifa_name, iface) || (p->ifa_flags & IFF_LOOPBACK))
            continue;
#ifdef _WIN32
        lan_index = htonl(p->index);
#endif
        *ip = ((struct sockaddr_in *)p->ifa_addr)->sin_addr;
        *mask = ((struct sockaddr_in *)p->ifa_netmask)->sin_addr.s_addr;
        count++;
    }
    freeifaddrs(list);
    return count == 1;
}
_Static_assert(sizeof(Packet) <= 1232, "discovery exceeds IPv6 minimum MTU");
static void transmit(int sock, const struct sockaddr_in *to, Packet *out, int peer, int local, int count,
                     const uint8_t *instance) {
    size_t len = instance ? 16 : 0;
    out->head.role = instance ? 'B' : 'D';
    if (instance)
        memcpy(out->tail, instance, len);
    if (instance)
        tag(out->tail + len, peer, (uint8_t *)out, sizeof(Frame) + len);
    else
        for (int i = 0; i < count; i++)
            if (i != local)
                tag(out->tail + i * 32, i, (uint8_t *)out, sizeof(Frame));
    sendto(sock, (const char *)out, sizeof(Frame) + (instance ? 48 : 32 * count), 0, (const struct sockaddr *)to,
           sizeof *to);
}
// Discovery shares the transport poll loop. Keep the original 1.5 s
// window, nonce and work limits even under sustained unrelated traffic.
static struct {
    int fd, replies, budget;
    int64_t end;
    struct in_addr ip;
    uint32_t mask, seen;
    Packet out;
    uint8_t nonce[32];
    Peer peers[LIMIT];
} lan = {.fd = -1};
int lan_poll(const Policy *p, int local, const uint8_t *digest, uint16_t port) {
    const char *iface = options.iface;
    if (!iface) return -1;
    if (millis() < lan.end) return lan.budget ? lan.fd : -1;
    if (lan.fd >= 0) socket_close(lan.fd);
    lan.fd = -1;
    lan.end = millis() + LAN_WINDOW_MS;
    if (!local_ip(iface, &lan.ip, &lan.mask)) return -1;
    int sock = nonblock(socket(AF_INET, SOCK_DGRAM, 0)), one = 1;
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(42420)};
    if (sock < 0)
        return -1;
#ifdef _WIN32
    if (setsockopt(sock, IPPROTO_IP, IP_UNICAST_IF, (const char *)&lan_index, sizeof lan_index) ||
#elif defined(__APPLE__)
    unsigned index = if_nametoindex(iface);
    if (!index || setsockopt(sock, IPPROTO_IP, IP_BOUND_IF, &index, sizeof index) ||
#else
    if (setsockopt(sock, SOL_SOCKET, SO_BINDTODEVICE, iface, strlen(iface) + 1) ||
#endif
        setsockopt(sock, SOL_SOCKET, SO_BROADCAST, (const char *)&one, sizeof one) ||
        setsockopt(sock, IPPROTO_IP, IP_TTL, (const char *)&one, sizeof one) ||
        bind(sock, (struct sockaddr *)&addr, sizeof addr)) {
        socket_close(sock);
        return -1;
    }
    addr.sin_addr.s_addr = INADDR_BROADCAST;
    memset(&lan.out, 0, sizeof lan.out);
    memcpy(lan.out.head.magic, "AXISLAN4", 8);
    memcpy(lan.out.head.port, &port, 2);
    memcpy(lan.out.head.key, members[local].key, 32);
    memcpy(lan.out.head.digest, digest, 32);
    memcpy(lan.out.head.ip, &lan.ip, 4);
    randombytes(lan.nonce, 32);
    memcpy(lan.out.head.nonce, lan.nonce, 32);
    transmit(sock, &addr, &lan.out, -1, local, p->count, NULL);
    lan.replies = lan.seen = 0;
    lan.budget = 128;
    lan.fd = sock;
    return sock;
}
void lan_receive(const Policy *p, int local, const uint8_t *digest, const uint8_t *instance, int bridge) {
    int sock = lan.fd;
    uint32_t mask = lan.mask;
    struct in_addr ip = lan.ip;
    while (lan.budget && !stopping) {
        Packet in;
        struct sockaddr_in src;
        socklen_t sl = sizeof src;
        ssize_t n = recvfrom(sock, (char *)&in, sizeof in, 0, (struct sockaddr *)&src, &sl);
        if (n < 0) break;
        lan.budget--;
        if (n < (ssize_t)sizeof(Frame) + 48)
            continue;
        Frame *f = &in.head;
        int answer = f->role == 'B';
        if ((!answer && f->role != 'D') || n != (ssize_t)sizeof(Frame) + (answer ? 48 : 32 * p->count))
            continue;
        uint32_t remote = src.sin_addr.s_addr;
        unsigned host = ntohl(remote);
        unsigned port = f->port[0] * 256 + f->port[1];
        if (src.sin_port != htons(42420) || !port || remote == ip.s_addr ||
            ((remote ^ ip.s_addr) & mask) || !(remote & ~mask) || (remote & ~mask) == ~mask || !host ||
            (host >> 24) == 127 || IN_MULTICAST(host) || memcmp(f->ip, &remote, 4) ||
            memcmp(f->magic, "AXISLAN4", 8) || memcmp(f->digest, digest, 32) ||
            (answer && memcmp(f->nonce, lan.nonce, 32)))
            continue;
        int j = lookup(f->key);
        if (j < 0 || j == local ||
            !valid_tag(in.tail + (answer ? 16 : 32 * local), j, (uint8_t *)&in,
                       sizeof(Frame) + (answer ? 16 : 0)))
            continue;
        if (!answer) {
            if (lan.replies++ < 48) {
                memcpy(lan.out.head.nonce, f->nonce, 32);
                transmit(sock, &src, &lan.out, j, local, p->count, instance);
            }
            continue;
        }
        if (lan.seen & (1u << j)) continue;
        lan.seen |= 1u << j;
        if (bridge) {
            uint8_t endpoint[6];
            memcpy(endpoint, f->ip, 4);
            memcpy(endpoint + 4, f->port, 2);
            available(j, in.tail);
            advertise(j, 0, endpoint, 1);
            continue;
        }
        Peer *peer = lan.peers + j;
        char endpoint[32], text[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &src.sin_addr, text, sizeof text);
        snprintf(endpoint, sizeof endpoint, "%s:%u", text, port);
        if (strcmp(endpoint, peer->endpoint) || memcmp(peer->instance, in.tail, 16)) {
            install(p->nodes + j, j, endpoint, NULL);
            strcpy(peer->endpoint, endpoint);
            memcpy(peer->instance, in.tail, 16);
        }
    }
}
#ifndef AXIS_PACKET_FLOW
void start_tunnel(const Card *self, const char *priv) {
    setbuf(stdout, NULL);
#ifdef _WIN32
    CHECK(SetConsoleCtrlHandler(mesh_ctrl, TRUE), "cannot install console handler");
#else
    signal(SIGINT, stop);
    signal(SIGHUP, stop);
    signal(SIGTERM, stop);
#endif
    atexit(cleanup);
    if (self)
        launch(self, priv);
}
int running(void) {
    if (stopping)
        return 0;
    if (reload) {
        reload = 0;
        refresh_members();
    }
#ifdef _WIN32
    if (!engine || alive()) return 1;
    DWORD code;
    if (GetExitCodeThread(engine, &code) && code == 75) exit(75);
    CHECK(0, "AXIS tunnel exited unexpectedly");
#else
    if (engine < 0 || alive()) return 1;
    CHECK(retry, "AXIS tunnel exited unexpectedly");
#endif
    return 0;
}
#ifdef __APPLE__
void exit_dns(const char *address, const char *device);

// Keep the outer UDP path on its original gateway while the two /1 routes exist.
// A directly attached endpoint already has a more specific on-link route.
static char undo[SLOTS][128];
static int pins;
static void unpin(void) {
    while (pins)
        if (system(undo[--pins]))
            fprintf(stderr, "AXIS Mesh: check the endpoint host route\n");
}
static void pin(const char *via) {
    char cmd[128], line[256], gateway[16] = "";
    snprintf(cmd, sizeof cmd, "/sbin/route -n get %s", via);
    FILE *f = popen(cmd, "r");
    CHECK(f, "cannot inspect endpoint route");
    int routed = 0;
    while (fgets(line, sizeof line, f)) {
        if (strstr(line, "GATEWAY"))
            routed = 1;
        sscanf(line, " gateway: %15s", gateway);
    }
    CHECK(!pclose(f), "no endpoint route");
    if (!routed)
        return;
    struct in_addr ip;
    CHECK(inet_pton(AF_INET, gateway, &ip) == 1, "expected an IPv4 gateway");
    snprintf(cmd, sizeof cmd, "/sbin/route -n add -host %s %s", via, gateway);
    CHECK(!system(cmd), "cannot reserve endpoint route");
    snprintf(undo[pins], sizeof undo[0], "/sbin/route -n delete -host %s %s", via, gateway);
    if (!pins++) atexit(unpin);
}
#elif defined(__linux__)
#include "linux_exit.h"
#endif
static void check_subnet(const char *s, const Policy *p, const char *via) {
    char addr[16], bits[3], extra;
    struct in_addr ip;
    CHECK(sscanf(s, "%15[0-9.]/%2[0-9]%c", addr, bits, &extra) == 2 &&
              inet_pton(AF_INET, addr, &ip) == 1, "invalid IPv4 subnet");
    int n = atoi(bits);
    uint32_t a = ntohl(ip.s_addr);
    CHECK(n <= 32 && bits[0] != '0' && ((n >= 8 && a >> 24 == 10) ||
              (n >= 12 && a >> 20 == 0xac1) || (n >= 16 && a >> 16 == 0xc0a8)),
          "use a private subnet");
    uint32_t mask = UINT32_MAX << (32 - n);
    CHECK((a & mask) == a, "use the subnet base address");
    for (int i = 0; i <= 2; i++)
        CHECK((ntohl(inet_addr(i == 2 ? via : p->nodes[i].ip)) & mask) != a,
              "subnet overlaps a member or the tunnel endpoint");
}

// Both signed formats install the same host routes. Add the exit last
// so the engine can check source ownership before freezing the table.
void routes(const Policy *p, int me, char *private_seed, const char *(*bridge)(int, const char *)) {
    const char *via = options.via, *selected = options.selected;
    int gateway = options.exit_v4 ? 1 - me : -1;
    if (selected) {
        gateway = exit_member(p, me, selected);
        CHECK(gateway >= 0,
              "select another signed exit with axis peers");
    }
#ifndef _WIN32
    CHECK(!geteuid(), "connect requires root");
#endif
    for (int i = 0; i < p->count; i++)
        CHECK(!via || strcmp(via, p->nodes[i].ip), "endpoint overlaps membership");
    userspace = p->count - 1 > AXIS_KIF_PEERS ? "peer-limit" : NULL;
#ifdef __APPLE__
    outbound = bridge || (!options.iface && (via || !strcmp(p->info[me].endpoint, "-")));
#endif
    if (options.subnet) check_subnet(options.subnet, p, via);
    start_tunnel(p->nodes + me, private_seed);
    axis_wipe(private_seed, 65);
    // Bind the tunnel before allocating ephemeral per-peer bridge ports.
    if (bridge) node_init();
    for (int j = 0; j <= p->count; j++) {
        int i = j == p->count ? gateway : j;
        if (i < 0 || i == me || (i == gateway && j != p->count)) continue;
        CHECK(!stopping && alive(), "group startup interrupted");
        const char *ip = via ? via : p->info[i].endpoint;
        char endpoint[32] = "-", allowed[64];
        if (!*ip || !strcmp(ip, "-")) ip = NULL;
        if (!bridge && !ip && options.iface) continue; // install on verified discovery
        if (!bridge && ip) snprintf(endpoint, sizeof endpoint, "%s:42100", ip);
        if (options.subnet)
            snprintf(allowed, sizeof allowed, "%s/32,%s", p->nodes[i].ip, options.subnet);
        if (directory_group(p)) {
            CHECK(bridge, "format 7 needs automatic paths");
            bridge(i, ip);
            snprintf(allowed, sizeof allowed, "%s/32", p->nodes[i].ip);
            add_route(allowed);
            continue;
        }
        install(p->nodes + i, i, bridge ? bridge(i, ip) : endpoint,
                i == gateway ? "0.0.0.0/1,128.0.0.0/1" : options.subnet ? allowed : NULL);
    }
    if (!bridge && !options.iface) axis_wipe(psk, sizeof psk);
    if (via || gateway >= 0) {
        const char *peer = p->nodes[gateway >= 0 ? gateway : 1-me].ip;
#ifdef _WIN32
        int ok = probe_gateway(peer);
#else
        char cmd[128];
#ifdef __linux__
        snprintf(cmd, sizeof cmd, "ping -n -q -c 3 -W 1 %s >/dev/null", peer);
#else
        snprintf(cmd, sizeof cmd, "/sbin/ping -n -q -c 3 -o -W 1000 %s >/dev/null", peer);
#endif
        int ok = !system(cmd);
#endif
        CHECK(ok || (gateway < 0 && !options.subnet), "gateway did not respond, routes unchanged");
        if (ok) printf("Connected to %s\n", peer);
    }
    if (options.subnet) add_route(options.subnet);
    if (gateway >= 0) {
        const char *ip = p->nodes[gateway].ip;
        if (via) pin(via);
        else for (int i = 0; i < p->count; i++)
            if (i != me && strcmp(p->info[i].endpoint, "-")) pin(p->info[i].endpoint);
        exit_dns(ip, device);
        CHECK(!stopping && alive(), "exit startup interrupted");
        add_route("0.0.0.0/1");
        add_route("128.0.0.0/1");
        printf("Routing IPv4 and system DNS via %s. IPv6 stays local.\n", ip);
    }
    if (options.iface) printf("Discovering signed peers on %s.\n", options.iface);
    else printf("Signed peer routes ready: %d members.\n", p->count);
}

#endif
static int private_v4(uint32_t h) {
    return (h >> 24) == 10 || (h >> 20) == 0xac1 || (h >> 16) == 0xc0a8 || (h >> 22) == 0x191;
}
int usable_v4(const uint8_t raw[4]) {
    uint32_t ip;
    memcpy(&ip, raw, 4);
    uint32_t h = ntohl(ip);
    if (!h) return 0;
    if (!private_v4(h))
        return 1;
    struct ifaddrs *list;
    if (getifaddrs(&list)) return 0;
    int match = 0;
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET) continue;
        uint32_t local = ((struct sockaddr_in *)it->ifa_addr)->sin_addr.s_addr;
        uint32_t mask = ((struct sockaddr_in *)it->ifa_netmask)->sin_addr.s_addr;
        if (mask && local != ip && !((local ^ ip) & mask) && (ip & ~mask) != ~mask) match = 1;
    }
    freeifaddrs(list);
    return match;
}
// Only additional global-scope IPv4 addresses fit for remote reachability.
// Use the signed card's existing spare bytes, without enlarging the roster.
void gather_alternates(Card *c) {
    struct ifaddrs *list;
    if (getifaddrs(&list)) return;
    unsigned count = 0;
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET ||
            !(it->ifa_flags & IFF_UP) || (it->ifa_flags & IFF_LOOPBACK)) continue;
        Addr a = {.v4 = *(struct sockaddr_in *)it->ifa_addr};
        if (!valid_address(&a) || private_v4(ntohl(a.v4.sin_addr.s_addr)) ||
            !memcmp(ipbytes(&a), c->hints.v4, 4)) continue;
        memcpy(c->alternate[count++], ipbytes(&a), 4);
        if (count == sizeof c->alternate / sizeof c->alternate[0]) break;
    }
    freeifaddrs(list);
}
int public_ipv4(Addr *a) {
    return a->sa.sa_family == AF_INET && valid_address(a) && ipbytes(a)[0] &&
           !private_v4(ntohl(a->v4.sin_addr.s_addr));
}

// Reuse the admission event loop in a short-lived child. No vault,
// passphrase, bearer seed or socket descriptor crosses the exec boundary.
#ifdef AXIS_PACKET_FLOW
int worker_running(int action) { return 0; } // no delegated administrator
#else
int worker_running(int action) {
#ifdef _WIN32
    static HANDLE child;
    if (child && (action < 0 || WaitForSingleObject(child, 0) != WAIT_TIMEOUT)) {
        if (action < 0) { TerminateProcess(child, 1); WaitForSingleObject(child, INFINITE); }
        CloseHandle(child);
        child = NULL;
    }
    if (!child && action > 0) {
        char file[MAX_PATH], args[] = "axis-mesh --home . redeem-pending";
        STARTUPINFOA si = {.cb=sizeof si};
        PROCESS_INFORMATION pi;
        DWORD n = GetModuleFileNameA(NULL, file, MAX_PATH);
        if (!n || n >= MAX_PATH || !CreateProcessA(file, args, NULL, NULL, FALSE,
                CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return 0;
        CloseHandle(pi.hThread);
        child = pi.hProcess;
    }
    return child != NULL;
#else
    static pid_t child;
    if (child > 0 && waitpid(child, NULL, WNOHANG) == child) child = 0;
    if (child > 0 && action < 0) {
        kill(child, SIGTERM);
        while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
        child = 0;
    }
    if (child <= 0 && action > 0) {
        long limit = sysconf(_SC_OPEN_MAX);
        if (limit < 0) return 0;
        child = fork();
        if (!child) {
            for (long fd=3; fd<limit; fd++) close(fd);
            execl(executable, "axis-mesh", "--home", ".", "redeem-pending", (char *)0);
            _exit(127);
        }
    }
    return child > 0;
#endif
}
#endif
