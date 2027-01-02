// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// For a network that drops UDP. Two TCP connections that start toward each other become one, without
// a listener, if each provider lets the other's first packet in. As in port_match.h one end needs a
// port it keeps. It dials from that port to many ports of the other's address, while the other end
// dials from many ports of its own. Measured between a phone and a home line, both behind their
// provider's NAT: three of these met within 3 s, in one of two attempts.
//
// The stream then proves both members as a private one does (private_tcp.h) and carries records in
// their encryption. The end without UDP starts all this, so other members never see a TCP dial.
enum { DIALS = 512, DIAL_MS = 15, STALE_DIAL_MS = 3500 };
static struct {
    int peer, guessing, count, held; // held: keeps the dialing port ours
    uint16_t port, origin;
    unsigned tried;
    int64_t until, next;
    struct pollfd fd[DIALS];
    int64_t since[DIALS]; // of the dial, or -1 once connected
} dial = {.peer = -1, .held = -1};
// Our TCP address, asked from a service that answers over TCP.
static struct { int fd, sent; int64_t until, when; uint8_t request[20], at[6]; } tcp_question = {.fd = -1};

static void dial_close(void) {
    for (int k = 0; k < dial.count; k++) if ((int)dial.fd[k].fd >= 0) socket_close(dial.fd[k].fd);
    if (dial.held >= 0) socket_close(dial.held);
    dial.held = dial.peer = -1;
    dial.count = 0;
}
static int dial_from(uint16_t from, const Addr *to) {
    int fd = nonblock(socket(AF_INET, SOCK_STREAM, 0)), one = 1;
    if (fd < 0) return -1;
    Addr local = {.v4.sin_family = AF_INET};
    *port(&local) = htons(from);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
#ifdef SO_REUSEPORT
    setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, (const char *)&one, sizeof one);
#endif
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
    if (!protect(fd, 0) || bind(fd, &local.sa, addrsize(0)) ||
        (to && connect(fd, &to->sa, addrsize(0)) && !socket_connecting())) {
        socket_close(fd);
        return -1;
    }
    return fd;
}
static int dialing(int i) { return dial.peer == i; }
static void dial_open(int i, int guessing) {
    if (dial.peer >= 0) return;
    more_sockets();
    dial.guessing = guessing;
    dial.until = now + MATCH_MS + STALE_DIAL_MS;
    dial.next = now;
    dial.tried = 0;
    randombytes((uint8_t *)&dial.origin, sizeof dial.origin);
    dial.port = 0;
    if (guessing) {
        Addr a = {.v4.sin_family = AF_INET};
        socklen_t n = addrsize(0);
        dial.held = dial_from(0, NULL);
        if (dial.held < 0 || getsockname(dial.held, &a.sa, &n)) { dial_close(); return; }
        dial.port = ntohs(*port(&a));
    }
    dial.peer = i;
    printf("%s dialing over TCP %s\n", peers[i].inner, guessing ? "from one port" : "from many ports");
}
// The port that a member without UDP should dial, once we have begun for it.
int dial_port(int i) { return dialing(i) && dial.guessing ? dial.port : 0; }
// It has no UDP and this is its address.
void connect_without_udp(int i, const uint8_t ip[4]) {
    Link *l = &links[i];
    memcpy(l->tcp_address, ip, 4);
    if (!connect_reachable(i) && !own_scattered()) dial_open(i, 1);
}
// We have none, and this is where it dials from.
void connect_tcp_offered(int i, const uint8_t endpoint[6]) {
    Link *l = &links[i];
    if (now > l->tcp_offered_at + NOTICE_MS) l->tcp_offers = 0; // a new dial uses a new port
    int j = 0;
    while (j < l->tcp_offers && memcmp(l->tcp_offered[j], endpoint, 6)) j++;
    if (j == OBSERVERS) return;
    if (j == l->tcp_offers) memcpy(l->tcp_offered[l->tcp_offers++], endpoint, 6);
    l->tcp_offered_at = now;
    if (!connect_reachable(i)) dial_open(i, 0);
}
static int dial_target(Addr *a) {
    Link *l = &links[dial.peer];
    *a = (Addr){.v4.sin_family = AF_INET};
    if (!dial.guessing) {
        const uint8_t *e = l->tcp_offered[dial.tried++ % l->tcp_offers];
        memcpy(ipbytes(a), e, 4);
        memcpy(port(a), e + 4, 2);
        return usable_v4(e);
    }
    uint16_t guess;
    do guess = dial.origin + mirrored(dial.tried++); while (guess < 1024);
    memcpy(ipbytes(a), l->tcp_address, 4);
    *port(a) = htons(guess);
    return usable_v4(l->tcp_address);
}
static void dial_tick(void) {
    if (dial.peer < 0) return;
    int i = dial.peer, first = memcmp(peers[self].key, peers[i].key, 32) < 0;
    if (now >= dial.until || connect_reachable(i)) { dial_close(); return; }
    // A carrier may count connections. One end opens each place once, the other reuses stale ones.
    for (; dial.next <= now && dial.next < dial.until - STALE_DIAL_MS; dial.next += dial.guessing ? GUESS_MS : DIAL_MS / 5) {
        int k = dial.count;
        if (k == DIALS) {
            if (!dial.guessing) break;
            for (k = 0; k < DIALS && dial.since[k] >= 0 && now < dial.since[k] + STALE_DIAL_MS; k++);
            while (k < DIALS && dial.since[k] < 0) k++;
            if (k >= DIALS) break;
            if ((int)dial.fd[k].fd >= 0) socket_close(dial.fd[k].fd);
        } else dial.count++;
        Addr a;
        int fd = dial_target(&a) ? dial_from(dial.port, &a) : -1;
        dial.fd[k] = (struct pollfd){fd, POLLOUT, 0};
        dial.since[k] = now;
    }
    if (poll(dial.fd, dial.count, 0) <= 0) return;
    for (int k = 0; k < dial.count; k++) {
        if ((int)dial.fd[k].fd < 0 || !dial.fd[k].revents) continue;
        int error = 0;
        socklen_t n = sizeof error;
        if (dial.since[k] >= 0 && (getsockopt(dial.fd[k].fd, SOL_SOCKET, SO_ERROR, (char *)&error, &n) || error)) {
            socket_close(dial.fd[k].fd);
            dial.fd[k].fd = -1;
            continue;
        }
        // Several can meet. One end speaks on its first, the other waits to be spoken to.
        if (first || dial.since[k] < 0) {
            int fd = dial.fd[k].fd;
            dial.fd[k].fd = -1;
            dial_close();
            printf("%s TCP dials met\n", peers[i].inner);
            candidate_met(i, fd, first);
            return;
        }
        dial.since[k] = -1;
        dial.fd[k].events = POLLIN;
    }
}
// Address of ours as TCP sees it. 1: known, 0: asked, -1: nobody answers.
int tcp_address(uint8_t ip[4]) {
    if (tcp_question.when && now < tcp_question.when + 2 * PATH_LEASE_MS) { memcpy(ip, tcp_question.at, 4); return 1; }
    if (tcp_question.fd < 0) {
        Addr service;
        if (now < tcp_question.until + PATH_LEASE_MS && tcp_question.until) return -1;
        if (!tcp_observer(&service)) return 0;
        tcp_question.fd = dial_from(0, &service);
        tcp_question.sent = 0;
        tcp_question.until = now + PATH_LEASE_MS / 3;
        return 0;
    }
    uint8_t b[600];
    struct pollfd p = {tcp_question.fd, tcp_question.sent ? POLLIN : POLLOUT, 0};
    if (poll(&p, 1, 0) > 0) {
        if (!tcp_question.sent) {
            stun_question(tcp_question.request);
            tcp_question.sent = send(p.fd, (const char *)tcp_question.request, 20, 0) == 20;
            if (tcp_question.sent) return 0;
        } else {
            int n = recv(p.fd, (char *)b, sizeof b, 0);
            if (n > 0 && stun_answer(tcp_question.request, b, n, tcp_question.at)) tcp_question.when = now;
        }
    } else if (now < tcp_question.until) return 0;
    socket_close(tcp_question.fd);
    tcp_question.fd = -1;
    tcp_question.until = now;
    return tcp_question.when == now ? (memcpy(ip, tcp_question.at, 4), 1) : -1;
}
static void dial_reset(void) {
    dial_close();
    if (tcp_question.fd >= 0) socket_close(tcp_question.fd);
    tcp_question.fd = -1;
    tcp_question.until = tcp_question.when = 0;
}
