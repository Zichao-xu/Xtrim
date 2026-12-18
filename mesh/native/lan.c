#define _GNU_SOURCE
#include "mesh.h"
#include <dirent.h>
#include <sysexits.h>
#include "axis_kif.h"
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#else
#include <sys/prctl.h>
#endif
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>

static volatile sig_atomic_t stopping;
char **mesh_argv;
static int retry, userspace;
static char executable[PATH_MAX];
static pid_t engine = -1;
static char device[IFNAMSIZ];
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
        fprintf(stderr, "AXIS Mesh: reconnecting in userspace\n");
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
            ok = (!expected || strstr(reply, expected));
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
        if ((userspace || getenv("AXIS_MESH_RECONNECT")) && setenv("AXIS_MESH_USER", "1", 1))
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
    char secret[65];
    hex(secret, psk[index], 32);
    snprintf(msg, sizeof msg, "peer=2\n%s %s %s:%s\n\n", c->key, endpoint, cidr, secret);
    axis_wipe(secret, sizeof secret);
    CHECK(request(device, msg, NULL), "cannot install signed peer");
    axis_wipe(msg, sizeof msg);
}
static void add_route(const char *cidr) {
    pid_t child = fork();
    if (!child) {
#ifdef __APPLE__
        execl("/sbin/route", "route", "-n", "add", "-net", cidr, "-interface", device, (char *)0);
#else
        execlp("ip", "ip", "route", "add", cidr, "dev", device, "proto", "static", (char *)0);
#endif
        _exit(127);
    }
    int status;
    CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status),
          "cannot install peer route");
}

#ifdef __linux__
void install(const Card *c, int index, const char *endpoint, int reset) {
    char cidr[24];
    snprintf(cidr, sizeof cidr, "%s/32", c->ip);
    configure_peer(c, index, endpoint, reset, cidr);
    if (!reset)
        add_route(cidr);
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
    uint8_t key[32], instance[16];
    char endpoint[32];
} Peer;
int64_t millis(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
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
    sendto(sock, out, sizeof(Frame) + (instance ? 48 : 32 * count), 0, (const struct sockaddr *)to,
           sizeof *to);
}
static int exchange(const Policy *p, int local, const char *iface, const SigningKey *key,
                    const uint8_t *digest, const uint8_t *instance, Peer *peers) {
    struct in_addr ip;
    uint32_t mask;
    if (!local_ip(iface, &ip, &mask))
        return -1;
    int sock = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0), one = 1;
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(42420)};
    if (sock < 0)
        return -1;
    if (setsockopt(sock, SOL_SOCKET, SO_BINDTODEVICE, iface, strlen(iface) + 1) ||
        setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &one, sizeof one) ||
        setsockopt(sock, IPPROTO_IP, IP_TTL, &one, sizeof one) ||
        bind(sock, (struct sockaddr *)&addr, sizeof addr)) {
        close(sock);
        return -1;
    }
    addr.sin_addr.s_addr = INADDR_BROADCAST;
    Packet out = {.head = {.magic = "AXISLAN4", .port = {42100 >> 8, 42100 & 255}}};
    memcpy(out.head.key, peers[local].key, 32);
    memcpy(out.head.digest, digest, 32);
    memcpy(out.head.ip, &ip, 4);
    uint8_t nonce[32];
    randombytes(nonce, 32);
    memcpy(out.head.nonce, nonce, 32);
    transmit(sock, &addr, &out, -1, local, p->count, NULL);
    int replies = 0, count = 0;
    unsigned seen = 0;
    int64_t end = millis() + 1500;
    for (int i = 0; i < 128 && !stopping; i++) {
        struct pollfd wait = {sock, POLLIN, 0};
        int64_t left = end - millis();
        if (left <= 0 || poll(&wait, 1, (int)left) <= 0)
            break;
        Packet in;
        struct sockaddr_in src;
        socklen_t sl = sizeof src;
        ssize_t n = recvfrom(sock, &in, sizeof in, 0, (struct sockaddr *)&src, &sl);
        if (n < (ssize_t)sizeof(Frame) + 48)
            continue;
        Frame *f = &in.head;
        int answer = f->role == 'B';
        if ((!answer && f->role != 'D') || n != (ssize_t)sizeof(Frame) + (answer ? 48 : 32 * p->count))
            continue;
        uint32_t remote = src.sin_addr.s_addr;
        unsigned host = ntohl(remote);
        unsigned port = f->port[0] * 256 + f->port[1];
        if (src.sin_port != addr.sin_port || !port || remote == ip.s_addr ||
            ((remote ^ ip.s_addr) & mask) || !(remote & ~mask) || (remote & ~mask) == ~mask || !host ||
            (host >> 24) == 127 || IN_MULTICAST(host) || memcmp(f->ip, &remote, 4) ||
            memcmp(f->magic, "AXISLAN4", 8) || memcmp(f->digest, digest, 32) ||
            (answer && memcmp(f->nonce, nonce, 32)))
            continue;
        int j = 0;
        while (j < p->count && memcmp(f->key, peers[j].key, 32))
            j++;
        if (j == p->count || j == local ||
            !valid_tag(in.tail + (answer ? 16 : 32 * local), j, (uint8_t *)&in,
                       sizeof(Frame) + (answer ? 16 : 0)))
            continue;
        if (!answer) {
            if (replies++ < 48) {
                memcpy(out.head.nonce, f->nonce, 32);
                transmit(sock, &src, &out, j, local, p->count, instance);
            }
            continue;
        }
        if (seen & (1u << j))
            continue;
        seen |= 1u << j;
        count++;
        Peer *peer = peers + j;
        char endpoint[32], text[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &src.sin_addr, text, sizeof text);
        snprintf(endpoint, sizeof endpoint, "%s:%u", text, port);
        if (strcmp(endpoint, peer->endpoint) || memcmp(peer->instance, in.tail, 16)) {
            install(p->nodes + j, j, endpoint, peer->endpoint[0] != 0);
            strcpy(peer->endpoint, endpoint);
            memcpy(peer->instance, in.tail, 16);
        }
    }
    close(sock);
    // Preserve the per-window verification budget even on a busy LAN.
    int64_t remaining = end - millis();
    if (remaining > 0 && !stopping)
        poll(NULL, 0, (int)remaining);
    return count;
}
#endif
void start_tunnel(const Card *self, const char *priv) {
    setbuf(stdout, NULL);
    signal(SIGINT, stop);
    signal(SIGHUP, stop);
    signal(SIGTERM, stop);
    atexit(cleanup);
    if (self)
        launch(self, priv);
}
int running(void) {
    if (stopping)
        return 0;
    if (engine < 0 || alive()) return 1;
    CHECK(retry, "AXIS tunnel exited unexpectedly");
    return 0;
}
#ifdef __linux__
void serve(const Policy *p, int local, const char *iface, const char *priv, const SigningKey *key,
           const uint8_t *digest) {

    CHECK(*iface && strlen(iface) < IFNAMSIZ, "invalid LAN interface");
    uint8_t instance[16];
    randombytes(instance, 16);
    Peer peers[LIMIT] = {0};
    for (int i = 0; i < p->count; i++)
        unhex(peers[i].key, p->nodes[i].key);
    start_tunnel(p->nodes + local, priv);
    int previous = -2;
    while (!stopping && alive()) {
        int count = exchange(p, local, iface, key, digest, instance, peers);
        if (count != previous) {
            if (count < 0)
                puts("Waiting for a LAN interface with one IPv4 address.");
            else
                printf("Discovered %d/%d peers\n", count, p->count - 1);
            previous = count;
        }
        if (count < 0 && !stopping)
            poll(NULL, 0, 2000);
    }
    CHECK(stopping || retry, "AXIS tunnel exited unexpectedly");
}
#endif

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
#endif

void connect_pair(const Policy *p, int me, char *priv, const char *via, const char *subnet, int exit_v4) {
    const Card *peer = &p->nodes[1 - me];
    char endpoint[32] = "-", host[24], allowed[64];
    CHECK(!geteuid(), "connect requires root");
    if (via) {
        CHECK(strcmp(via, peer->ip) && strcmp(via, p->nodes[me].ip), "endpoint overlaps membership");
        snprintf(endpoint, sizeof endpoint, "%s:42100", via);
    }
    snprintf(host, sizeof host, "%s/32", peer->ip);
    snprintf(allowed, sizeof allowed, "%s", host);
#ifdef __APPLE__
    outbound = via != NULL;
    if (subnet) {
        check_subnet(subnet, p, via);
        snprintf(allowed, sizeof allowed, "%s,%s", host, subnet);
    }
    if (exit_v4)
        strcpy(allowed, "0.0.0.0/1,128.0.0.0/1");
#endif
    start_tunnel(p->nodes + me, priv);
    axis_wipe(priv, 65);
    configure_peer(peer, 1 - me, endpoint, 0, allowed);
    axis_wipe(psk, sizeof psk);
    add_route(host);
#ifdef __APPLE__
    if (via) {
        char cmd[128];
        snprintf(cmd, sizeof cmd, "/sbin/ping -n -q -c 3 -o -W 1000 %s >/dev/null", peer->ip);
        int ok = !system(cmd);
        CHECK(ok || (!exit_v4 && !subnet), "gateway did not respond, routes unchanged");
        if (ok)
            printf("Connected to %s\n", peer->ip);
    }
    if (subnet)
        add_route(subnet);
    if (exit_v4) {
        pin(via);
        exit_dns(peer->ip, device);
        add_route("0.0.0.0/1");
        add_route("128.0.0.0/1");
        printf("Routing IPv4 and system DNS via %s. IPv6 and more specific routes stay local.\n", peer->ip);
    }
#endif
    printf("Signed peer %s via %s. Send traffic to initiate.\n", peer->ip, via ? via : "inbound UDP");
    while (running())
        poll(NULL, 0, 500);
}

// Direct groups install every signed host before the optional default route.
// Endpoints are transport hints only. Only the selected identity may own /1s.
void connect_group(const Policy *p, int me, char *priv, const char *selected) {
    int gateway = -1;
    if (selected) {
        for (int i = 0; i < p->count; i++)
            if (!strcmp(p->nodes[i].key, selected) || !strcmp(p->nodes[i].ip, selected))
                gateway = i;
        CHECK(gateway >= 0 && gateway != me && !strcmp(p->info[gateway].role, "exit"),
              "select another signed exit with axis peers");
    }
    CHECK(!geteuid(), "connect requires root");
    // KIF 247 checks source ownership per peer. Overlapping exit prefixes
    // need the userspace longest-prefix check across all signed members.
    userspace = p->count - 1 > AXIS_KIF_PEERS || (gateway >= 0 && p->count > 2);
#ifdef __APPLE__
    outbound = !strcmp(p->info[me].endpoint, "-");
#endif
    start_tunnel(p->nodes + me, priv);
    axis_wipe(priv, 65);
    for (int j = 0; j <= p->count; j++) {
        int i = j == p->count ? gateway : j;
        if (i < 0 || i == me || (i == gateway && j != p->count)) continue;
        CHECK(!stopping && alive(), "group startup interrupted");
        char endpoint[32] = "-", host[24];
        if (strcmp(p->info[i].endpoint, "-"))
            snprintf(endpoint, sizeof endpoint, "%s:42100", p->info[i].endpoint);
        snprintf(host, sizeof host, "%s/32", p->nodes[i].ip);
        configure_peer(&p->nodes[i], i, endpoint, 0,
                       i == gateway ? "0.0.0.0/1,128.0.0.0/1" : host);
        add_route(host);
    }
    axis_wipe(psk, sizeof psk);
#ifdef __APPLE__
    if (gateway >= 0) {
        const char *ip = p->nodes[gateway].ip;
        for (int i = 0; i < p->count; i++)
            if (i != me && strcmp(p->info[i].endpoint, "-")) pin(p->info[i].endpoint);
        exit_dns(ip, device);
        CHECK(!stopping && alive(), "exit startup interrupted");
        add_route("0.0.0.0/1");
        add_route("128.0.0.0/1");
        printf("Routing IPv4 and system DNS via %s. IPv6 stays local.\n", ip);
    }
#endif
    printf("Signed peer routes ready: %d members.\n", p->count);
    while (running()) poll(NULL, 0, 500);
}
