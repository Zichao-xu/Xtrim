// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// Two peers and Connect, nothing else: no directory, member or role.
#include "paths.h"
#include <ifaddrs.h>
#include <sys/socket.h>
#include <sys/wait.h>

_Noreturn void net_fail(const char *why) {
    fprintf(stderr, "connect test: %s\n", why);
    exit(1);
}
#include "roam.h"
// The wire. Connect never probes this host, so documentation addresses stand for the two ends.
#undef sendto
#undef recvfrom
#undef recvmsg
#undef sendmsg
#undef getifaddrs
#undef freeifaddrs
#undef if_nametoindex
ssize_t sendmsg(int, const struct msghdr *, int);
int getifaddrs(struct ifaddrs **);
void freeifaddrs(struct ifaddrs *);
unsigned if_nametoindex(const char *);
ssize_t sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
ssize_t recvfrom(int, void *, size_t, int, struct sockaddr *, socklen_t *);
static uint16_t ports[2];
static const char *ends[] = {"192.0.2.1", "192.0.2.2"};
static int simulating, attempts;
static int64_t first_alternate;
ssize_t wire_send(int fd, const void *b, size_t n, int flags, const struct sockaddr *to, socklen_t len) {
    if (roaming) return roam_send(b, n, to);
    if (simulating) {
        const struct sockaddr_in *a = (const struct sockaddr_in *)to;
        CHECK(a && a->sin_family == AF_INET, "unexpected simulated destination");
        if (a->sin_addr.s_addr == inet_addr(ends[1]) && !first_alternate) first_alternate = now;
        attempts++;
        return n;
    }
    struct sockaddr_in a;
    for (int i = 0; i < 2 && to && to->sa_family == AF_INET; i++) {
        memcpy(&a, to, sizeof a);
        if (a.sin_addr.s_addr != inet_addr(ends[i])) continue;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        return sendto(fd, b, n, flags, (struct sockaddr *)&a, sizeof a);
    }
    return sendto(fd, b, n, flags, to, len);
}
ssize_t wire_receive(int fd, void *b, size_t n, int flags, struct sockaddr *from, socklen_t *len) {
    if (roaming) return roam_receive(b, n, from, len);
    ssize_t r = recvfrom(fd, b, n, flags, from, len);
    struct sockaddr_in *a = (struct sockaddr_in *)from;
    for (int i = 0; i < 2 && r >= 0 && a && a->sin_family == AF_INET; i++)
        if (a->sin_addr.s_addr == htonl(INADDR_LOOPBACK) && a->sin_port == htons(ports[i]))
            a->sin_addr.s_addr = inet_addr(ends[i]);
    return r;
}
// A phone with two interfaces that lead nowhere besides its own route. The system refuses
// a send through them, and with it everything else the socket sends at that moment.
static struct ifaddrs extra[2];
static struct sockaddr_in extra_ip[2], extra_mask;
int wire_getifaddrs(struct ifaddrs **out) {
    if (!refusing) return getifaddrs(out);
    static char names[2][4] = {"xa", "xb"};
    for (int i = 0; i < 2; i++) {
        extra_ip[i] = (struct sockaddr_in){.sin_family = AF_INET, .sin_addr.s_addr = htonl(0x0a090001 + (i << 8))};
        extra_mask = (struct sockaddr_in){.sin_family = AF_INET, .sin_addr.s_addr = htonl(0xffffff00)};
        extra[i] = (struct ifaddrs){.ifa_next = i ? NULL : extra + 1, .ifa_name = names[i], .ifa_flags = IFF_UP | IFF_RUNNING,
                                    .ifa_addr = (struct sockaddr *)(extra_ip + i), .ifa_netmask = (struct sockaddr *)&extra_mask};
    }
    *out = extra;
    return 0;
}
void wire_freeifaddrs(struct ifaddrs *list) { if (list != extra) freeifaddrs(list); }
unsigned wire_index(const char *name) {
    return refusing && name[0] == 'x' ? 100 + (unsigned)name[1] : if_nametoindex(name);
}
ssize_t wire_sendmsg(int fd, const struct msghdr *msg, int flags) {
    if (!refusing) return sendmsg(fd, msg, flags);
    refused = now;
    refusals++;
    errno = ENETUNREACH;
    return -1;
}
ssize_t wire_recvmsg(int fd, struct msghdr *msg, int flags) {
    CHECK(msg->msg_iovlen == 1, "unexpected receive buffer");
    msg->msg_controllen = 0;
    return wire_receive(fd, msg->msg_iov[0].iov_base, msg->msg_iov[0].iov_len,
                        flags, msg->msg_name, &msg->msg_namelen);
}
#ifdef ROAM_V66
int main(void) { test_roam(); }
#else
static int received, relay_fd;
#ifndef ROAM_V67
#include "udp.h"
static int refused_fd = -1;
static int refuse_pin(int fd, unsigned link) {
    CHECK(link == 1 && fcntl(fd,F_GETFD) >= 0, "pin must see an open socket");
    refused_fd = fd;
    return 0;
}
static int refuse_default(int fd, int f) { return 0; }
static void test_ice_binding(void) {
    unsigned link = 1;
    ConnectHost local = {.protect=refuse_default, .primary_link=&link, .uplinks=1,
                         .pin_link=refuse_pin, .ice="172.23.0.0/16"};
    host = &local;
    udp_socket_config_t cfg = {.bind_address="127.0.0.1"};
    CHECK(udp_create_socket(&cfg) == INVALID_SOCKET && refused_fd >= 0,
          "unprotected ICE socket escaped");
    CHECK(fcntl(refused_fd,F_GETFD) < 0 && errno == EBADF, "unprotected socket left open");
    host = NULL;
    puts("ICE discarded the socket when physical binding failed");
}
#endif
static void receive(int peer, const uint8_t *data, size_t n) {
    received += n == 4 && data[0] == 1 && data[1] == 'p' && data[2] == peer;
}
static uint8_t outer[4];
static void carry(int peer, const void *data, size_t n) {
    uint8_t b[1100];
    memcpy(b, data, n);
    memcpy(b, outer, 4); // what a relay adds
    send(relay_fd, b, n, 0);
}
static uint16_t free_port(void) {
    Addr a = {.v4.sin_family = AF_INET};
    socklen_t n = addrsize(0);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(fd >= 0 && !bind(fd, &a.sa, n) && !getsockname(fd, &a.sa, &n), "no free port");
    close(fd);
    return ntohs(*port(&a));
}
// direct: the hints name the other's port. Otherwise only signals can lead to a path.
static int run(const Peer *peers, const char *net, int self, int direct) {
    int other = !self, sent = 0;
    uint8_t key[32], instance[2][16] = {{1}, {2}};
    memset(key, 5, sizeof key);
    ConnectHost host = {.context = "connect test", .port = ports[self], .ice = direct ? NULL : net, .receive = receive, .signal = carry};
    memcpy(host.instance, instance[self], 16);
    connect_open(&host, peers, 2, self);
    now = millis();
    connect_relay(-1, !direct);
    if (!direct) {
        connect_available(other, instance[other]);
        connect_exchange(other, key);
    }
    int64_t end = now + 10000, next = 0, done = 0;
    while (now < end && !(done && now >= done)) {
        now = millis();
        connect_tick();
        if (now >= next) {
            uint8_t packet[4] = {1, 'p', self};
            sent += connect_send(other, packet, sizeof packet) == 1;
            next = now + 50;
        }
        // Keep answering while the other end finishes.
        if (!done && sent >= 5 && received >= 5) done = now + 1500;
        struct pollfd p[] = {{udp[0], POLLIN, 0}, {udp[1], POLLIN, 0}, {relay_fd, POLLIN, 0}};
        if (poll(p, 3, 20) <= 0) continue;
        now = millis();
        for (int f = 0; f < 2; f++) if (p[f].revents & POLLIN) connect_read(f);
        uint8_t b[1100];
        ssize_t n = p[2].revents & POLLIN ? recv(relay_fd, b, sizeof b, 0) : 0;
        if (n > 0) connect_signal(other, b, n);
    }
    int ok = done && (connect_rtt(other) >= 0) == direct;
    connect_close();
    if (!ok) fprintf(stderr, "peer %d, %s: sent %d, received %d\n", self, direct ? "hints" : "signals", sent, received);
    return ok;
}
// Advance the real path scheduler without a socket or any received packets.
// The final slot is reserved by Mesh for the signed endpoint, even when all
// the member's ordinary alternates are absent.
static int64_t first_retry(int slot, const char *alternate) {
    ConnectHost h = {0};
    Peer list[2] = {0};
    list[1].port = 1;
    inet_pton(AF_INET, ends[0], list[1].v4[0]);
    if (alternate) inet_pton(AF_INET, alternate, list[1].v4[slot]);
    host = &h;
    simulating = 1;
    first_alternate = attempts = 0;
    udp[0] = 0;
    connect_peers(list, 2, 0, NULL);
    for (now = 1; now < PATH_LEASE_MS / 2; now += RETRY_MS) connect_tick();
    udp[0] = -1;
    connect_close();
    simulating = 0;
    return first_alternate ? first_alternate - 1 : 0;
}
static void test_hints(void) {
    first_retry(0, NULL);
    int single = attempts;
    first_retry(1, ends[0]);
    CHECK(single && attempts == single, "duplicate hint reset the backoff");
    int64_t normal = first_retry(1, ends[1]);
    CHECK(normal, "next hint must not wait for lease expiration");
    for (int i = 2; i < ALTERNATES; i++)
        CHECK(first_retry(i, ends[1]) == normal, "sparse hint skipped during recovery");
    printf("Connect: %d alternate positions first tried at %lld ms, duplicate preserves backoff\n",
           ALTERNATES - 1, (long long)normal);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--roam-only")) {
        test_roam();
        return 0;
    }
    test_hints();
#ifndef ROAM_V67
    test_ice_binding();
#endif
    if (argc > 1) return argc != 2 || strcmp(argv[1], "--hints-only") != 0;
    // ICE uses real sockets. A tunnel address would not carry packets back to this host.
    char net[INET_ADDRSTRLEN + 3] = "";
    struct ifaddrs *list, *it;
    CHECK(!getifaddrs(&list), "no interfaces");
    for (it = list; it && !*net; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || (it->ifa_flags & IFF_LOOPBACK) ||
            !(it->ifa_flags & IFF_UP) || !(it->ifa_flags & IFF_BROADCAST)) continue;
        memcpy(outer, &((struct sockaddr_in *)it->ifa_addr)->sin_addr, 4);
        inet_ntop(AF_INET, outer, net, INET_ADDRSTRLEN);
        strcat(net, "/32");
    }
    freeifaddrs(list);
    CHECK(*net, "this test needs a network interface besides loopback");
    setenv("AXIS_MESH_IPV4_ONLY", "1", 1);
    pid_t child[4];
    for (int direct = 0; direct < 2; direct++) {
        for (int i = 0; i < 2; i++) ports[i] = free_port();
        int pair[2];
        CHECK(!socketpair(AF_UNIX, SOCK_DGRAM, 0, pair), "no relay");
        for (int self = 0; self < 2; self++) {
            pid_t pid = child[2 * direct + self] = fork();
            CHECK(pid >= 0, "cannot fork");
            if (pid) continue;
            relay_fd = pair[self];
            Peer peers[2] = {{.key = {1}, .inner = "10.255.255.1"}, {.key = {2}, .inner = "10.255.255.2"}};
            for (int i = 0; i < 2; i++) {
                memset(peers[i].secret, i == self ? 0 : 9, 32);
                if (!direct) continue;
                inet_pton(AF_INET, ends[i], peers[i].v4[0]);
                peers[i].port = ports[i];
            }
            _exit(!run(peers, net, self, direct));
        }
        close(pair[0]), close(pair[1]);
    }
    int ok = 1, status;
    for (int i = 0; i < 4; i++) ok &= waitpid(child[i], &status, 0) == child[i] && !status;
    CHECK(ok, "two peers did not reach each other");
    puts("Connect alone: two peers met by address hints, and by signals through a relay");
}
#endif
