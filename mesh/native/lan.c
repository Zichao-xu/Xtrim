#define _GNU_SOURCE
#include "mesh.h"
#ifndef __linux__
void serve(const Policy *p, int local, const char *iface, const char *priv, const SigningKey *key,
           const uint8_t *digest) {
    CHECK(0, "LAN interfaces require Linux");
}
#else
#include <dirent.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>

static volatile sig_atomic_t stopping;
static pid_t engine = -1;
static char device[IFNAMSIZ];
static void stop(int sig) { stopping = 1; }
static int alive(void) {
    if (engine <= 0)
        return 0;
    pid_t result = waitpid(engine, NULL, WNOHANG);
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
}
static int request(const char *dev, const char *msg, const char *expected) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    snprintf(a.sun_path, sizeof a.sun_path, "/run/axis/%s.sock", dev);
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0)
        return 0;
    struct timeval tv = {.tv_sec = 2};
    struct ucred cred;
    socklen_t size = sizeof cred;
    char reply[32768];
    size_t n = 0;
    int ok = 0;
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) ||
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv) ||
        connect(s, (struct sockaddr *)&a, sizeof a) ||
        getsockopt(s, SOL_SOCKET, SO_PEERCRED, &cred, &size) || cred.pid != engine)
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
    DIR *dir = opendir("/run/axis");
    if (!dir)
        return 0;
    char expected[128];
    snprintf(expected, sizeof expected, "listen_port=42100\nlocal_public_key=%s\n", pub);
    struct dirent *e;
    while ((e = readdir(dir))) {
        char *s = e->d_name;
        if (strncmp(s, "axis", 4))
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
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    CHECK(n > 0 && n < (ssize_t)sizeof exe - 1, "cannot locate AXIS Mesh");
    exe[n] = 0;
    char *base = strrchr(exe, '/') + 1;
    CHECK((size_t)(base - exe) + sizeof "axis-tun" <= sizeof exe, "path too long");
    strcpy(base, "axis-tun");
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
        if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() != parent)
            _exit(1);
        if (dup2(fds[0], STDIN_FILENO) < 0)
            _exit(1);
        execl(exe, "axis-tun", "-R", (char *)0);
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

    CHECK(found, "cannot start matching managed axis-tun beside axis-mesh");
    printf("Started %s at %s/32\n", device, self->ip);
}
void install(const Card *c, int index, const char *endpoint, int reset) {
    char msg[256], cidr[24];
    snprintf(cidr, sizeof cidr, "%s/32", c->ip);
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
    if (reset)
        return;
    pid_t child = fork();
    if (!child) {
        execlp("ip", "ip", "route", "add", cidr, "dev", device, "proto", "static", (char *)0);
        _exit(127);
    }
    int status;
    CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status),
          "cannot install peer route");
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
void start_tunnel(const Card *self, const char *priv) {
    setbuf(stdout, NULL);
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    atexit(cleanup);
    if (self)
        launch(self, priv);
}
int running(void) {
    if (stopping)
        return 0;
    CHECK(engine < 0 || alive(), "AXIS tunnel exited unexpectedly");
    return 1;
}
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
    CHECK(stopping, "AXIS tunnel exited unexpectedly");
}
#endif
