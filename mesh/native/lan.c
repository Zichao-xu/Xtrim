#define _GNU_SOURCE
#include "transport.h"
#include "axis_kif.h"
#ifdef __linux__
#include <axis/rtnl.h>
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
static volatile sig_atomic_t stopping;
#ifndef AXIS_PACKET_FLOW
// The engine, axis-tun next to this program, is a process of its own. It gets the interface as a
// profile on standard input, its peers as WireGuard's UAPI "set", and ends when that input closes.
static char device[IFNAMSIZ];
static void engine_profile(char *out, size_t cap, const Card *self, const char *priv, unsigned port) {
    const char *why = user_reason();
    int n = snprintf(out, cap, "[Interface]\nPrivateKey = %s\nAddress = %s/32\nListenPort = %u\nTable = off\nDataPath = %s%s\n\n",
                     priv, self->ip, port, why ? "userspace " : "auto", why ? why : "");
    CHECK(n > 0 && (size_t)n < cap, "cannot prepare tunnel");
}
// 1: the whole reply reports success (and holds `expected`), 0: read on, -1: refused.
static int engine_reply(const char *reply, size_t n, const char *expected) {
    if (n < 2 || strcmp(reply + n - 2, "\n\n")) return 0;
    if (n < 9 || strcmp(reply + n - 9, "errno=0\n\n")) return -1;
    if (!expected) return 1;
    unsigned port;
    const char *field = strstr(reply, "listen_port=");
    if (!strstr(reply, expected) || !field || sscanf(field, "listen_port=%u", &port) != 1 || !port || port > UINT16_MAX) return -1;
    tunnel_port = htons(port);
    return 1;
}
#endif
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
#endif
#include <sys/un.h>
#include <sys/wait.h>

static int retry;
static char executable[PATH_MAX];
static pid_t engine = -1;
static int engine_input = -1;
static void stop(int sig) { stopping = 1; }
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
        close(engine_input);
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
        if ((ok = engine_reply(reply, n, expected)))
            break;
    }
done:
    close(s);
    return ok > 0;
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
static void launch(const Card *self, const char *priv) {
    unsigned listen = 42100;
#ifdef __APPLE__
    uint32_t size = sizeof executable;
    CHECK(!_NSGetExecutablePath(executable, &size), "cannot locate AXIS Mesh");
    // An outbound session can coexist with a listening gateway: take a free source port. The
    // kernel path needs a nonzero one.
    struct sockaddr_in a = {.sin_family = AF_INET};
    socklen_t n = sizeof a;
    int probe = socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(probe >= 0 && !bind(probe, (struct sockaddr *)&a, n) && !getsockname(probe, (struct sockaddr *)&a, &n), "no free UDP port");
    close(probe);
    listen = ntohs(a.sin_port);
#else
    strcpy(executable, "/proc/self/exe");
#endif
    char path[PATH_MAX], profile[512];
    CHECK(realpath(executable, path), "cannot locate AXIS Mesh");
    char *base = strrchr(path, '/') + 1;
    CHECK((size_t)(base - path) + sizeof "axis-tun" <= sizeof path, "path too long");
    strcpy(base, "axis-tun");
    CHECK(!access(path, X_OK), "axis-tun is missing next to AXIS Mesh");
    int fds[2];
    CHECK(!pipe(fds) && !fcntl(fds[1], F_SETFD, FD_CLOEXEC), "cannot prepare configuration pipe");
    engine_profile(profile, sizeof profile, self, priv, listen);
    CHECK(write(fds[1], profile, strlen(profile)) == (ssize_t)strlen(profile), "cannot prepare tunnel");
    axis_wipe(profile, sizeof profile);
    engine_input = fds[1];
    engine = fork();
    if (engine == 0) {
        if (dup2(fds[0], STDIN_FILENO) < 0)
            _exit(1);
        close(fds[0]);
        execl(path, "axis-tun", "-f", "-", (char *)0);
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
#ifndef AXIS_PACKET_FLOW
// "-" as endpoint: an installed pair keeps its key and paths, only its allowance changes.
static void configure_peer(const Card *c, int index, const char *endpoint, int reset, const char *cidr) {
    char msg[512], secret[65], allowed[64], *save;
    if (reset) {
        snprintf(msg, sizeof msg, "set=1\npublic_key=%s\nremove=true\n\n", c->key);
        CHECK(request(device, msg, NULL), "cannot retire old peer session");
    }
    if (!cidr) return;
    int n = snprintf(msg, sizeof msg, "set=1\npublic_key=%s\n", c->key);
    if (strcmp(endpoint, "-")) {
        hex(secret, psk[index], 32);
        n += snprintf(msg + n, sizeof msg - n, "preshared_key=%s\nendpoint=%s\n", secret, endpoint);
        axis_wipe(secret, sizeof secret);
    }
    n += snprintf(msg + n, sizeof msg - n, "replace_allowed_ips=true\n");
    snprintf(allowed, sizeof allowed, "%s", cidr);
    for (char *a = strtok_r(allowed, ",", &save); a; a = strtok_r(NULL, ",", &save))
        n += snprintf(msg + n, sizeof msg - n, "allowed_ip=%s\n", a);
    snprintf(msg + n, sizeof msg - n, "\n");
    CHECK(request(device, msg, NULL), "cannot install signed peer");
    axis_wipe(msg, sizeof msg);
}
#endif
static void add_route(const char *cidr) { network_change("add", cidr, 0); }

// What a member may source and receive here: its own /32, its signed subnet and, for the exit
// this device selected, both IPv4 halves (longest match keeps every other owner, spec §7.6).
static int exit_gateway = -1;
static void allowance(const Policy *p, int i, char *out, size_t n) {
    int k = snprintf(out, n, "%s/32", p->nodes[i].ip);
    if (strcmp(p->info[i].subnet, "-")) k += snprintf(out + k, n - k, ",%s", p->info[i].subnet);
    if (i == exit_gateway) snprintf(out + k, n - k, ",0.0.0.0/1,128.0.0.0/1");
}
void enable_pair(int i, const char *endpoint, int reset) {
    char allowed[64];
    allowance(network, i, allowed, sizeof allowed);
    configure_peer(network->nodes + i, i, endpoint, reset, allowed);
}
// A signed subnet gets an OS route unless it overlaps a network this device is attached to.
int routed_subnet(const Policy *p, int me, int i) {
    uint32_t base, mask;
    if (i == me || !private_subnet(p->info[i].subnet, &base, &mask)) return 0;
    struct ifaddrs *list;
    if (getifaddrs(&list)) return 0;
    int local = 0;
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET) continue;
        uint32_t ip = ntohl(((struct sockaddr_in *)it->ifa_addr)->sin_addr.s_addr);
        uint32_t m = ntohl(((struct sockaddr_in *)it->ifa_netmask)->sin_addr.s_addr);
        if (m != UINT32_MAX && ((ip & mask) == base || (base & m) == (ip & m))) local = 1;
    }
    freeifaddrs(list);
    return !local;
}
int retained(const Policy *a, int i, const Policy *b) {
    for (int j = 0; j < b->count; j++)
        if (!strcmp(a->nodes[i].key, b->nodes[j].key) &&
            !memcmp(&a->nodes[i].auth, &b->nodes[j].auth, sizeof(Public)) &&
            !memcmp(a->nodes[i].admission, b->nodes[j].admission, 32)) return j;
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
    char host[24], before[64], after[64];
    int old_exit = exit_gateway;
    exit_gateway = exit_member(next, self, options.selected);
    if (options.selected && exit_gateway < 0) puts("Selected exit withdrawn: IPv4 beyond members stays blocked until reconnect");
    for (int i = 0; i < old->count; i++) {
        if (i == me) continue;
        int j = retained(old, i, next);
        if (j < 0 && pair_installed(i)) configure_peer(old->nodes + i, i, "-", 1, NULL);
        if (j < 0 || strcmp(old->nodes[i].ip, next->nodes[j].ip)) {
            snprintf(host, sizeof host, "%s/32", old->nodes[i].ip);
            network_change("delete", host, 0);
        }
        if (routed_subnet(old, me, i) && (j < 0 || strcmp(old->info[i].subnet, next->info[j].subnet)))
            network_change("delete", old->info[i].subnet, 0);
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
        if (i < 0 || strcmp(old->nodes[i].ip, next->nodes[j].ip)) add_route(host);
        if (routed_subnet(next, self, j) && (i < 0 || strcmp(old->info[i].subnet, next->info[j].subnet) ||
                                             !routed_subnet(old, me, i)))
            add_route(next->info[j].subnet);
        if (i < 0 || !pair_installed(i)) continue;
        // A retained pair keeps its key; only a changed signed allowance is rewritten.
        int saved = exit_gateway;
        exit_gateway = old_exit;
        allowance(old, i, before, sizeof before);
        exit_gateway = saved;
        allowance(next, j, after, sizeof after);
        if (strcmp(before, after)) configure_peer(next->nodes + j, j, "-", 0, after);
    }
}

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
static void exit_tick(void);
int running(void) {
    if (stopping)
        return 0;
    exit_tick();
#ifdef _WIN32
    if (!engine || alive()) return 1;
    DWORD code;
    if (GetExitCodeProcess(engine, &code) && code == 75) exit(75);
    CHECK(0, "AXIS tunnel exited unexpectedly");
#else
    if (engine < 0 || alive()) return 1;
    CHECK(retry, "AXIS tunnel exited unexpectedly");
#endif
    return 0;
}
#ifdef __APPLE__
void exit_dns(const char *address, const char *device);
#elif defined(__linux__)
#include "linux_exit.h"
#endif
// Outer route protection, once for every platform: with an exit selected, Mesh's own outer IPv4
// sockets stay on the uplink found before the default routes, wherever paths move later.
static unsigned uplink;
static char uplink_name[IFNAMSIZ];
static void find_uplink(void) {
    Hints h;
    gather_hints(&h);
    struct ifaddrs *list;
    CHECK(!getifaddrs(&list), "cannot list interfaces");
    for (struct ifaddrs *it = list; it; it = it->ifa_next)
        if (it->ifa_addr && it->ifa_addr->sa_family == AF_INET &&
            !memcmp(&((struct sockaddr_in *)it->ifa_addr)->sin_addr, h.v4, 4)) {
#ifdef _WIN32
            uplink = it->index;
#else
            uplink = if_nametoindex(it->ifa_name);
#endif
            snprintf(uplink_name, sizeof uplink_name, "%s", it->ifa_name);
        }
    freeifaddrs(list);
    CHECK(uplink, "an exit needs an IPv4 uplink");
}
void outer_socket(int fd, int f) {
    if (fd < 0 || f || !options.selected) return;
    if (!uplink) find_uplink();
#ifdef _WIN32
    DWORD index = htonl(uplink);
    CHECK(!setsockopt(fd, IPPROTO_IP, IP_UNICAST_IF, (const char *)&index, sizeof index), "cannot keep the uplink");
#elif defined(__APPLE__)
    CHECK(!setsockopt(fd, IPPROTO_IP, IP_BOUND_IF, &uplink, sizeof uplink), "cannot keep the uplink");
#else
    CHECK(!setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, uplink_name, strlen(uplink_name) + 1), "cannot keep the uplink");
#endif
}
// Member host routes, then each signed subnet that is not local here. The default routes wait
// for the exit's first authenticated pair and its DNS answer (exit_tick).
void routes(const Policy *p, int me, char *private_seed) {
    exit_gateway = exit_member(p, me, options.selected);
#ifndef _WIN32
    CHECK(!geteuid(), "connect requires root");
#endif
    userspace = p->count - 1 > AXIS_KIF_PEERS ? "peer-limit" : NULL;
    start_tunnel(p->nodes + me, private_seed);
    axis_wipe(private_seed, 65);
    node_init(); // bind the tunnel before allocating ephemeral per-peer bridge ports
    for (int i = 0; i < p->count; i++) {
        if (i == me) continue;
        CHECK(!stopping && alive(), "group startup interrupted");
        char host[24];
        snprintf(host, sizeof host, "%s/32", p->nodes[i].ip);
        add_route(host);
        if (routed_subnet(p, me, i)) add_route(p->info[i].subnet);
        else if (strcmp(p->info[i].subnet, "-")) printf("Signed subnet %s is local here; not routed\n", p->info[i].subnet);
    }
    printf("Signed peer routes ready: %d members.\n", p->count);
}
// The exit's default routes and DNS, once its pair answers a DNS query through the tunnel.
// Non-blocking: Mesh forwards that query itself.
static struct { int fd, tries, done; int64_t next; unsigned char q[17]; } dns = {.fd = -1};
static void exit_tick(void) {
    if (exit_gateway < 0 || dns.done || !has_pair(exit_gateway) || millis() < dns.next) return;
    const char *ip = network->nodes[exit_gateway].ip;
#ifdef __APPLE__
    int standard = 0; // SystemConfiguration takes the service port directly
#else
    int standard = 1;
#endif
    if (dns.fd >= 0 && dns_answered(dns.fd, dns.q)) {
        socket_close(dns.fd);
        dns.fd = -1;
        dns.done = 1;
        exit_dns(ip, device);
#ifdef __APPLE__
        // XNU looks up 0.0.0.0 for the IP_BOUND_IF fallback. Leave this-network
        // space (0/8) alone so that lookup still finds the physical default.
        for (int bits = 8; bits >= 2; --bits) {
            char prefix[16];
            snprintf(prefix, sizeof prefix, "%d.0.0.0/%d", 1 << (8 - bits), bits);
            add_route(prefix);
        }
#else
        add_route("0.0.0.0/1");
#endif
        add_route("128.0.0.0/1");
        printf("Routing IPv4 and system DNS via %s. IPv6 stays local.\n", ip);
        return;
    }
    if (dns.fd >= 0) socket_close(dns.fd);
    CHECK(dns.tries++ < 30, "exit DNS unavailable; check the gateway service and version");
    dns.fd = dns_probe(ip, device, standard, dns.q);
    dns.next = millis() + 1000;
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
// Offline LAN discovery: send one authenticated request to every private on-link
// IPv4 broadcast address. Only members can verify it; paths still need a fresh proof.
void lan_seek(int fd, const uint8_t *b, size_t n) {
    static int enabled;
    int on = 1;
    if (!enabled) enabled = !setsockopt(fd, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof on);
    struct ifaddrs *list;
    if (!enabled || getifaddrs(&list)) return;
    for (struct ifaddrs *it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET ||
            !(it->ifa_flags & IFF_UP) || (it->ifa_flags & IFF_LOOPBACK)) continue;
        struct sockaddr_in to = *(struct sockaddr_in *)it->ifa_addr;
        uint32_t mask = ((struct sockaddr_in *)it->ifa_netmask)->sin_addr.s_addr;
        if (!private_v4(ntohl(to.sin_addr.s_addr)) || !mask || mask == 0xffffffff) continue;
        to.sin_addr.s_addr |= ~mask;
        to.sin_port = htons(HUB_PORT);
        sendto(fd, (const char *)b, n, 0, (struct sockaddr *)&to, sizeof to);
    }
    freeifaddrs(list);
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
