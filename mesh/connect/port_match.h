// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// Cellular networks often give every destination its own random outer port, so the port an observer
// saw says nothing about the one a member has to reach. The public address does stay. If the other
// end keeps its port, both can search: this end knocks from many ports, each with its own random
// outer port, while the other end tries random ports of this address. One meeting is enough. That
// socket then carries the path, and the usual checks prove it. Nothing is relayed.
//
// The NAT need not be random. On the phone measured here every destination had its own counters, and 40
// sockets toward one address got three runs of neighboring ports. So guesses go from coarse to fine:
// by the time their spacing is the length of a run, one has hit it. For random ports that is no worse.
//
// With 256 of 64512 ports open a guess succeeds once in 252. At 200 guesses per second the mean is
// 1.3 s, and 10 s miss in 1 of 2800 searches. Measured between a phone and a home line, both behind
// their provider's NAT: met after 94 and 233 guesses.
#ifndef _WIN32
#include <sys/resource.h>
#endif
enum { MATCH_PORTS = 256, GUESS_MS = 5, MATCH_MS = 10000, KNOCKS = 64 /* per tick */, MATCHED = 2 /* Addr.auxiliary of the first */ };
static struct { int fd, used; } matched[SLOTS];
static struct {
    int peer, ports;
    unsigned cursor;
    int64_t until, next;
    struct pollfd fd[MATCH_PORTS];
} search = {.peer = -1};

// Where both ends change ports, neither can search. But a NAT that counts up can be predicted for a
// moment. Each end asks observers from a fresh socket, tells the other which port it is about to get,
// and then opens all its sockets toward the one port the other announced. If each end really gets its
// own announced port, those two sockets face each other. Measured on a home line with two addresses:
// the counter moved 22 to 78 in 0.2 to 0.8 s, and 256 sockets covered the announced port in 5 of 5
// attempts. How fast it moves is the business of the other customers, so two questions measure that.
enum { MIDDLE = 64, // of the 128 ports that 256 sockets take on each of two addresses
       FRESH_MS = 900, ANSWERS_MS = 300, AGAIN_MS = 1000, APART_MS = 150, MOST_PER_SECOND = 5000 };
static struct {
    uint8_t at[6], question[OBSERVERS][20], seen[OBSERVERS][6]; // at: address, port
    uint8_t first[6]; // the earlier of two samples
    int questions, answers, socket, turn, answering;
    int64_t asked, sampled, measured, told, opened;
    double rate, lag[2]; // ports a second; ms from the sample to the opening when we spoke first, or answered
} meeting = {.rate = 100, .lag = {450, 100}};

static int matched_socket(const Addr *a) { return matched[a->auxiliary - MATCHED].fd; }
static void search_close(void) {
    for (int k = 0; k < search.ports; k++) if ((int)search.fd[k].fd >= 0) socket_close(search.fd[k].fd);
    search.ports = 0;
    search.peer = -1;
    meeting.asked = meeting.sampled = meeting.measured = meeting.told = meeting.opened = 0;
}
static void more_sockets(void) {
#ifndef _WIN32
    struct rlimit limit;
    if (!getrlimit(RLIMIT_NOFILE, &limit) && limit.rlim_cur < 4 * MATCH_PORTS) {
        rlim_t most = limit.rlim_max;
        limit.rlim_cur = most < 4 * MATCH_PORTS ? most : 4 * MATCH_PORTS;
        setrlimit(RLIMIT_NOFILE, &limit);
    }
#endif
}
// Counts through every 16-bit number, each power of two of them evenly spaced.
static uint16_t mirrored(unsigned k) {
    unsigned m = 0;
    for (int b = 0; b < 16; b++) m |= (k >> b & 1) << (15 - b);
    return m;
}
static void search_open(int i) {
    more_sockets();
    search.peer = i;
    search.cursor = 0;
    search.next = now;
    search.until = now + MATCH_MS;
    for (search.ports = 0; search.ports < MATCH_PORTS; search.ports++) {
        int fd = nonblock(socket(AF_INET, SOCK_DGRAM, 0));
        if (fd < 0) break;
        if (!protect(fd, 0)) { socket_close(fd); break; }
        search.fd[search.ports] = (struct pollfd){fd, POLLIN, 0};
    }
    printf("%s searching from %d ports\n", peers[i].inner, search.ports);
}
static void ask_ahead(void) {
    Addr services[OBSERVERS];
    meeting.questions = exit_observers(services, OBSERVERS);
    meeting.answers = 0;
    meeting.asked = now;
    meeting.socket = meeting.turn++ % search.ports; // new flows, or the NAT repeats an old answer
    for (int i = 0; i < meeting.questions; i++) {
        stun_question(meeting.question[i]);
        sendto(search.fd[meeting.socket].fd, (const char *)meeting.question[i], 20, 0, &services[i].sa, addrsize(0));
    }
}
static void hear_ahead(const uint8_t *b, size_t n) {
    for (int i = 0; i < meeting.questions; i++)
        if (stun_answer(meeting.question[i], b, n, meeting.seen[meeting.answers])) {
            memset(meeting.question[i], 0, 20);
            meeting.answers++;
            return;
        }
}
static void settle_ahead(void) {
    if (!meeting.asked || !meeting.answers || (meeting.answers < 2 && now < meeting.asked + ANSWERS_MS)) return;
    const uint8_t *last = meeting.seen[meeting.answers-1];
    unsigned newest = 0;
    for (int i = 0; i < meeting.answers; i++) {
        unsigned p = meeting.seen[i][4] << 8 | meeting.seen[i][5];
        if (!memcmp(meeting.seen[i], last, 4) && p > newest) newest = p;
    }
    uint8_t sample[6];
    memcpy(sample, last, 4);
    sample[4] = newest >> 8, sample[5] = newest;
    int64_t when = meeting.asked, apart = when - meeting.sampled;
    meeting.asked = 0;
    if (!meeting.sampled || apart > NOTICE_MS) {
        memcpy(meeting.first, sample, 6);
        meeting.sampled = when;
        return;
    }
    int moved = (int)newest - (meeting.first[4] << 8 | meeting.first[5]);
    if (!memcmp(meeting.first, sample, 4) && moved >= 0 && moved * 1000.0 / apart < MOST_PER_SECOND)
        meeting.rate = (meeting.rate + moved * 1000.0 / apart) / 2;
    meeting.sampled = 0;
    Link *l = &links[search.peer];
    meeting.answering = l->appointed && now < l->appointed + NOTICE_MS;
    newest += MIDDLE + (unsigned)(meeting.rate * meeting.lag[meeting.answering] / 1000);
    if (newest > 65535) newest -= 65536 - 1024;
    memcpy(meeting.at, last, 4);
    meeting.at[4] = newest >> 8, meeting.at[5] = newest;
    meeting.measured = when;
}
int appointment(int i, uint8_t out[6]) {
    if (search.peer != i) {
        if (search.peer >= 0) return 0;
        search_open(i);
        if (!search.ports) return -1;
    }
    search.until = now + MATCH_MS;
    if (meeting.measured && now < meeting.measured + FRESH_MS) {
        memcpy(out, meeting.at + 4, 2);
        memcpy(out + 2, meeting.at, 4);
        meeting.told = now;
        return 1;
    }
    if (meeting.opened && now < meeting.opened + AGAIN_MS) return 0;
    if (!meeting.asked) { if (!meeting.sampled || now >= meeting.sampled + APART_MS) ask_ahead(); }
    else if (now > meeting.asked + 2 * NOTICE_MS) { meeting.asked = 0; return -1; }
    return 0;
}
// Both appointments are known: open every socket toward theirs, all at once.
static void keep_appointment(void) {
    Link *l = &links[search.peer];
    if (!l->counting || !l->appointed || now > l->appointed + NOTICE_MS || !meeting.told) return;
    if (now >= meeting.measured + FRESH_MS) { // too late for ours, make another
        meeting.measured = meeting.told = 0;
        signal_hurry(search.peer);
        return;
    }
    const uint8_t *e = l->offered[l->offers-1];
    Addr a = {.v4.sin_family = AF_INET};
    memcpy(ipbytes(&a), e, 4);
    memcpy(port(&a), e + 4, 2);
    for (int k = 0; k < search.ports; k++) {
        uint8_t b[100], nonce[32];
        randombytes(nonce, sizeof nonce);
        tagged(b, search.peer, nonce, 0);
        sendto(search.fd[k].fd, (const char *)b, sizeof b, 0, &a.sa, addrsize(0));
    }
    double *lag = &meeting.lag[meeting.answering];
    *lag = (*lag + now - meeting.measured) / 2;
    printf("%s appointment: our counter moves %.0f ports a second, opened after %lld ms\n", peers[search.peer].inner,
           meeting.rate, (long long)(now - meeting.measured));
    l->appointed = meeting.measured = meeting.told = 0;
    meeting.opened = now;
}
// The path moves to the socket that was reached, and the regular probes prove it from there.
static void search_adopt(int k, Addr *a, const uint8_t *nonce) {
    int i = search.peer, slot = 0;
    while (slot < SLOTS && matched[slot].used) slot++;
    if (slot == SLOTS) return;
    matched[slot].fd = search.fd[k].fd;
    data_space(matched[slot].fd);
    matched[slot].used = 1;
    search.fd[k].fd = -1;
    search_close();
    a->auxiliary = MATCHED + slot;
    Path *p = links[i].paths;
    size_clear(i, 0, &p->wire);
    p->endpoint = *a;
    p->mapped = p->misses = p->outstanding = 0;
    p->deadline = p->pending_until = 0;
    p->expires = now + LEASE;
    const uint8_t *ip = ipbytes(a);
    printf("%s met on a matching port at %d.%d.%d.%d after %lld ms\n", peers[i].inner, ip[0], ip[1], ip[2], ip[3],
           (long long)(now - search.until + MATCH_MS));
    if (nonce) answer(i, 0, p, a, nonce);
    probe(i, 0, p, 1);
}
static void search_tick(void) {
    if (search.peer < 0) return;
    int i = search.peer;
    Link *l = &links[i];
    if (now >= search.until || l->active >= 0 || (!l->offers && !own_counting()) || !search.ports) { search_close(); return; }
    settle_ahead();
    keep_appointment();
    for (int n = 0; n < KNOCKS && now >= search.next && l->offers && !l->counting; n++) {
        const uint8_t *e = l->offered[search.cursor / search.ports % l->offers];
        Addr a = {.v4.sin_family = AF_INET};
        memcpy(ipbytes(&a), e, 4);
        memcpy(port(&a), e + 4, 2);
        uint8_t b[100], nonce[32];
        randombytes(nonce, sizeof nonce);
        tagged(b, i, nonce, 0);
        if (usable_v4(e)) sendto(search.fd[search.cursor % search.ports].fd, (const char *)b, sizeof b, 0, &a.sa, addrsize(0));
        if (++search.cursor % (search.ports * l->offers) == 0) search.next = now + NOTICE_MS;
    }
    if (poll(search.fd, search.ports, 0) <= 0) return;
    for (int k = 0; k < search.ports; k++) {
        if (!(search.fd[k].revents & POLLIN)) continue;
        uint8_t b[600], msg[100]; // room for a talkative observer
        Addr a = {0};
        socklen_t size = addrsize(0);
        int n = recvfrom(search.fd[k].fd, (char *)b, sizeof b, 0, &a.sa, &size), known = 0;
        if (k == meeting.socket && meeting.asked && n >= 20 && b[0] == 1 && b[1] == 1) { hear_ahead(b, n); continue; }
        for (int j = 0; j < l->offers; j++)
            known |= !memcmp(ipbytes(&a), l->offered[j], 4) && !memcmp(port(&a), l->offered[j] + 4, 2);
        if (!known) continue;
        // Either its guess reached this port, or this port's knock reached it.
        if (n == 100 && !memcmp(b, "AXQ6", 4)) {
            memcpy(msg, b, 68);
            memcpy(msg + 68, peers[self].key, 32);
            if (!valid_tag(b + 68, i, msg, sizeof msg)) continue;
            search_adopt(k, &a, NULL);
            return;
        }
        if (n == 36 && !memcmp(b, "AXP3", 4)) { search_adopt(k, &a, b + 4); return; }
    }
}
// The end that keeps its port, for a member that just answered.
void connect_scattered(int i, const uint8_t ip[4]) {
    Link *l = &links[i];
    int j = 0;
    if (now > l->scattered_at + LEASE) l->addresses = 0; // of a network it may have left
    while (j < l->addresses && memcmp(l->scattered[j], ip, 4)) j++;
    if (j == l->addresses) printf("%s changes ports at %d.%d.%d.%d\n", peers[i].inner, ip[0], ip[1], ip[2], ip[3]);
    if (j < l->addresses || l->addresses == OBSERVERS) {
        if (j == l->addresses) j = 0;
        memmove(l->scattered[j], l->scattered[j+1], (--l->addresses - j) * 4);
    }
    memcpy(l->scattered[l->addresses++], ip, 4);
    l->scattered_at = now;
    // Two windows in a row find nearly every port. After that the other address is probably wrong, and
    // a provider's table of flows is not ours to fill.
    if (l->active >= 0 || own_scattered() || now < l->guess_until + (l->windows % 2 ? 0 : l->windows ? LEASE : 0)) return;
    l->windows++;
    l->guess = now;
    l->tried = 0;
    randombytes((uint8_t *)&l->origin, sizeof l->origin);
    l->guess_until = now + MATCH_MS;
}
static void guess_tick(int i) {
    Link *l = &links[i];
    if (now >= l->guess_until) return;
    if (l->active >= 0 || udp[0] < 0) { l->guess_until = now; l->windows = 0; return; }
    if (l->guess < now - 4 * INTERVAL) l->guess = now - 4 * INTERVAL; // a late tick makes no burst
    for (; l->guess <= now; l->guess += GUESS_MS) {
        uint8_t nonce[32];
        uint16_t guess;
        Addr a = {.v4.sin_family = AF_INET};
        memcpy(ipbytes(&a), l->scattered[l->guesses++ % l->addresses], 4); // one of them faces us
        do {
            guess = l->origin + mirrored(l->tried++ / l->addresses);
            // Its knocks take the ports around the appointment. Look there every other time.
            const uint8_t *e = l->offers ? l->offered[l->offers-1] : NULL;
            if (l->counting && e && l->guess / GUESS_MS % 2) guess = (e[4] << 8 | e[5]) - 2 * MIDDLE + guess % (2 * MATCH_PORTS);
        } while (guess < 1024);
        *port(&a) = htons(guess);
        randombytes(nonce, sizeof nonce);
        tagged_probe(i, 0, &a, nonce, 0);
    }
}
static void match_tick(void) {
    for (int i = 0; i < npeers; i++) {
        if (i == self) continue;
        Link *l = &links[i];
        guess_tick(i);
        // After its offers, while it is still guessing. Members take turns.
        if (search.peer < 0 && own_scattered() && l->active < 0 && l->offers && now < l->offered_at + MATCH_MS &&
            !(l->paths[0].endpoint.auxiliary >= MATCHED && now < l->paths[0].expires)) search_open(i);
    }
    search_tick();
    for (int slot = 0; slot < SLOTS; slot++) {
        if (!matched[slot].used) continue;
        int needed = 0;
        for (int i = 0; i < npeers; i++) {
            Path *p = links[i].paths;
            needed |= (now < p->expires && p->endpoint.auxiliary == MATCHED + slot) ||
                      (now < p->pending_until && p->pending.auxiliary == MATCHED + slot);
        }
        if (needed) continue;
        socket_close(matched[slot].fd);
        matched[slot].used = 0;
    }
}
static void match_close(void) {
    search_close();
    for (int slot = 0; slot < SLOTS; slot++) {
        if (matched[slot].used) socket_close(matched[slot].fd);
        matched[slot].used = 0;
    }
}
