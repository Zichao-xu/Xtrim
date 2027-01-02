// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// A process per peer. Exchange batches over a local socket pair.
// Only the clock, network addresses and delivery change. Connect generates,
// authenticates and schedules its own probes.
static int refusing, refusals;
static int64_t refused;
static int legacy, roaming, online, next_packet, wait_for_peer, remote_id, drop_first;
enum { TIMER, MOVED, BOTH_BEFORE, BOTH_AFTER, STALE_FIRST, STALE_LAST, QUICK_RETURN,
       LOST_CHECK, COLD_FIRST, COLD_LAST, QUIET, REQUEST, BURST, STALE_REQUEST, LEGACY };
static int64_t last_probe, longest_gap;
static Addr remote;
typedef struct {
    int count, verified, delivered;
    uint8_t length[WINDOW], payload[WINDOW][UINT8_MAX];
} Batch;
static Batch *incoming, outgoing;

static ssize_t roam_send(const void *b, size_t n, const struct sockaddr *to) {
    // As recorded on an iPhone: the rest of that moment fails, and so does the next send after it.
    if (refusing && refused) {
        if (refused != now) refused = 0;
        errno = ENETUNREACH;
        return -1;
    }
    CHECK(to && to->sa_family == AF_INET, "unexpected roaming destination");
    const struct sockaddr_in *a = (const struct sockaddr_in *)to;
    if ((n == 100 && !memcmp(b, "AXQ6", 4)) || (n == 36 && !memcmp(b, "AXP3", 4))) {
        if (last_probe && now - last_probe > longest_gap) longest_gap = now - last_probe;
        last_probe = now;
    }
    if (!online || wait_for_peer || a->sin_addr.s_addr != remote.v4.sin_addr.s_addr || a->sin_port != remote.v4.sin_port)
        return n; // Includes stale hints and LAN broadcasts. Nothing leaves this test.
    if (drop_first) { drop_first = 0; return n; }
    CHECK(outgoing.count < WINDOW && n <= UINT8_MAX, "roaming batch overflow");
    int k = outgoing.count++;
    outgoing.length[k] = n;
    memcpy(outgoing.payload[k], b, n);
    return n;
}
static ssize_t roam_receive(void *b, size_t n, struct sockaddr *from, socklen_t *len) {
    if (next_packet == incoming->count) { errno = EAGAIN; return -1; }
    int k = next_packet++;
    wait_for_peer = 0;
    CHECK(*len >= sizeof remote.v4 && n >= incoming->length[k], "short roaming buffer");
    *len = sizeof remote.v4;
    memcpy(from, &remote.v4, *len);
    // Up to v66 a peer whose own checks still succeed ignores a request to be checked.
    if (legacy && incoming->length[k] == 100) return 0;
    memcpy(b, incoming->payload[k], incoming->length[k]);
    return incoming->length[k];
}
static void payload(int peer, const uint8_t *b, size_t n) {
    CHECK(peer == remote_id && n == 4 && !memcmp(b, "via", 3) && b[3] == peer, "wrong roaming payload");
    outgoing.delivered = 1;
}

// Count the time until *both* sides have a valid proof for the current
// endpoint, and separately check that bytes reach each peer in both directions.
static int exchange(int half, int *proof, int block, int event) {
    // One position per millisecond of one-way delay. The next batch
    // replaces the one just read, so it reaches Connect exactly half an RTT later.
    Batch flight[half];
    memset(flight, 0, sizeof flight);
    outgoing.delivered = 0;
    *proof = -1;
    // Same 40 s observation window as Xtrim #46.
    for (int t = -block; t <= 40000; t++, now++) {
        // #50: only A -> B fails. Keep carrying B's probes to A throughout.
        online = t >= 0 || self != 0;
        incoming = &flight[(t + block) % half];
        next_packet = 0;
        connect_read(0);
#if !defined(ROAM_V66) && !defined(ROAM_V67)
        if (!self && (((event == REQUEST || event == STALE_REQUEST) && !t) ||
                      ((event == BURST || event == LEGACY) && t >= -NOTICE_MS)))
            connect_demand(remote_id);
#endif
        connect_tick();
        Addr a;
        outgoing.verified = t >= 0 && observed_peer(remote_id, 0, &a) && equal(&a, &remote);
        if (outgoing.verified && *proof < 0) {
            uint8_t packet[] = {'v','i','a', self};
            CHECK(connect_send(remote_id, packet, sizeof packet) == 1, "cannot use verified path");
        }
        CHECK(send(udp[0], &outgoing, sizeof outgoing, 0) == sizeof outgoing &&
              recv(udp[0], incoming, sizeof *incoming, MSG_WAITALL) == sizeof *incoming, "roaming wire failed");
        outgoing.count = 0;
        if (outgoing.verified && incoming->verified) {
            if (*proof < 0) *proof = t;
            if (outgoing.delivered && incoming->delivered) return t;
        }
    }
    return -1;
}
static void suggest_remote(void) {
    uint8_t hint[6];
    memcpy(hint, ipbytes(&remote), 4);
    memcpy(hint + 4, port(&remote), 2);
    connect_suggest(remote_id, 0, hint, 0);
}
#if !defined(ROAM_V66) && !defined(ROAM_V67)
// Nothing is lost on the wire here. Checking interfaces that lead nowhere must not end the working path.
static int refused_uplinks(void) {
    enum { h_port = 42429 };
    int pair[2];
    CHECK(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair), "roaming wire unavailable");
    fflush(stdout);
    pid_t child = fork();
    CHECK(child >= 0, "cannot fork roaming peer");
    int side = !child;
    close(pair[!side]);
    Peer list[4] = {{.key={1}, .inner="10.255.255.1"}, {.key={2}, .inner="10.255.255.2"},
                    {.key={3}, .inner="10.255.255.3"}, {.key={4}, .inner="10.255.255.4"}};
    // Two members are offline. The search for them keeps trying new addresses.
    for (int i = 2; i < 4; i++) {
        memset(list[i].secret, i, 32);
        list[i].port = h_port;
        for (int k = 0; k < ALTERNATES; k++) memcpy(list[i].v4[k], (uint8_t[]){198, 51, 100, 20 * i + k}, 4);
    }
    remote_id = !side;
    ConnectHost h = {.context = "roaming test", .port = h_port, .receive = payload, .uplinks = !side};
    memset(list[remote_id].secret, 9, 32);
    list[remote_id].port = h.port;
    const char *ip = side ? "192.0.2.1" : "192.0.2.2";
    inet_pton(AF_INET, ip, list[remote_id].v4[0]);
    remote = (Addr){.v4 = {.sin_family = AF_INET, .sin_port = htons(h.port)}};
    inet_pton(AF_INET, ip, &remote.v4.sin_addr);
    refusing = !side;
    refused = refusals = 0;
    host = &h;
    if (!side) {
        // Open once for the packet options, then put the simulated wire in place of the socket.
        setenv("AXIS_MESH_IPV4_ONLY", "1", 1);
        connect_open(&h, list, 4, side);
        CHECK(udp[0] >= 0, "cannot open the uplink test");
        close(udp[0]);
    } else connect_peers(list, 4, side, NULL);
    udp[0] = pair[side];
    enum { half = 15, SPAN = 60000 };
    Batch flight[half];
    memset(flight, 0, sizeof flight);
    int up = 0, down = 0;
    online = 1;
    for (int t = 0; t < SPAN; t++, now++) {
        incoming = &flight[t % half];
        next_packet = 0;
        connect_read(0);
        // A quiet program wakes every 50 ms, which brings separate checks to the same moment.
        if (side || incoming->count || !(t % 50)) connect_tick();
        if (connect_rtt(remote_id) >= 0) up = 1;
        else if (up) down++;
        CHECK(send(udp[0], &outgoing, sizeof outgoing, 0) == sizeof outgoing &&
              recv(udp[0], incoming, sizeof *incoming, MSG_WAITALL) == sizeof *incoming, "roaming wire failed");
        outgoing.count = 0;
    }
    int tried = refusals;
    connect_close();
    if (!child) _exit(0);
    refusing = 0;
    unsetenv("AXIS_MESH_IPV4_ONLY");
    int status;
    CHECK(waitpid(child, &status, 0) == child && !status, "roaming peer failed");
    // Per interface: the first attempts, then one per lease, however many members are missing.
    int ok = up && !down && tried && tried <= 2 * (PATH_CHECK_MS / RETRY_MS + SPAN / PATH_LEASE_MS + 1);
    fprintf(stderr, "Refused uplinks %s: %d refused checks, working path down for %d ms of 60 s\n",
            ok ? "ok" : "FAIL", tried, down);
    return ok;
}
#endif
static int roam_pair(int rtt, int outage, int event) {
    now += PATH_LEASE_MS; // No shared rate-limit window between cases.
    int pair[2];
    CHECK(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair), "roaming wire unavailable");
    fflush(stdout);
    pid_t child = fork();
    CHECK(child >= 0, "cannot fork roaming peer");
    int side = !child;
    close(pair[!side]);
    Peer list[3] = {{.key={1}, .inner="10.255.255.1"}, {.key={2}, .inner="10.255.255.2"},
                    {.key={3}, .inner="10.255.255.3"}};
    // An offline third member once used B's address. Test both roster orders.
    int cold = event == COLD_FIRST || event == COLD_LAST;
    int stale = cold || event == STALE_FIRST || event == STALE_LAST;
    int b = event == STALE_FIRST || event == COLD_FIRST ? 2 : 1;
    if (b == 2) { Peer tmp = list[1]; list[1] = list[2]; list[2] = tmp; }
    remote_id = side ? 0 : b;
    ConnectHost h = {.context = "roaming test", .port = 42420, .receive = payload};
    host = &h;
    udp[0] = pair[side];
    memset(list[remote_id].secret, 9, 32);
    if (stale) memset(list[3-b].secret, 10 + side, 32);
    list[remote_id].port = h.port;
    // B's address in A's roster is stale from the beginning. A learns the
    // actual tuple just once, with a different port as well as a different IP.
    inet_pton(AF_INET, side ? "192.0.2.1" : "192.0.2.99", list[remote_id].v4[0]);
    remote.v4.sin_family = AF_INET;
    remote.v4.sin_port = htons(side ? h.port : h.port + 1);
    remote.v4.sin_addr.s_addr = inet_addr(side ? "192.0.2.1" : "192.0.2.2");
    int silent = event >= QUIET;
    if (silent && event != STALE_REQUEST) {
        // A single correct address, no renumbering and no local network event.
        memcpy(list[remote_id].v4[0], ipbytes(&remote), 4);
        list[remote_id].port = ntohs(*port(&remote));
    }
    connect_peers(list, stale ? 3 : 2, side ? b : 0, NULL);
    legacy = side && event == LEGACY;
    if (!side && (!silent || event == STALE_REQUEST)) suggest_remote();
    int proof, half = rtt / 2;
    CHECK(exchange(half, &proof, 0, TIMER) >= 0, "could not prime both paths");
    last_probe = longest_gap = 0;
#ifndef ROAM_V66
    if (stale && !side) connect_remember(3-b, 0, &remote);
#endif
    online = 0;
    if (!silent) {
        int64_t back = now + outage;
        for (now++; now < back; now++) connect_tick();
        now = back;
#if !defined(ROAM_V66) && !defined(ROAM_V67)
        if (side && event == MOVED && outage == 500) {
            // Rapid interface notices just before the handoff can use
            // the old path's whole reply budget. A fourth ordinary
            // request must still be throttled. A newly proved tuple
            // must complete in two RTTs despite those earlier replies.
            Batch old = {.count=WINDOW};
            for (int j=0; j<WINDOW; j++) {
                old.length[j] = 36;
                memcpy(old.payload[j],"AXP3",4);
                randombytes(old.payload[j]+4,32);
            }
            incoming = &old;
            next_packet = 0;
            online = 1;
            connect_read(0);
            CHECK(outgoing.count == 3, "old path reply limit");
            outgoing.count = 0;
            incoming = NULL;
        } else if (!side && event == MOVED && outage == 500) {
            // The old interface disappeared. Keep B's address, but
            // do not count A's proof from that interface after moving.
            connect_peers(list, 2, 0, NULL);
            connect_remember(remote_id, 0, &remote);
        }
#endif
        if (side) remote.v4.sin_addr.s_addr = inet_addr("198.51.100.1");
    }
#ifndef ROAM_V66
    online = 1;
    if (cold && !side) {
        // Both addresses came from disk. Neither has a proof in this process.
        connect_peers(list, 3, 0, NULL);
        connect_remember(1, 0, &remote);
        connect_remember(2, 0, &remote);
    }
    if (event == BOTH_BEFORE || event == BOTH_AFTER || event == LOST_CHECK) {
        // Each peer learns the other's new tuple exactly once, on either
        // side of the tick that consumes the network event.
        if (!side) remote.v4.sin_addr.s_addr = inet_addr("198.51.100.2");
        connect_network_changed();
        if (event == BOTH_AFTER) connect_tick();
        drop_first = event == LOST_CHECK;
        suggest_remote();
    } else if (!side && event && !silent) connect_network_changed();
#endif
    int data = exchange(half, &proof, silent ? outage : 0, event);
    int returned = 1;
#ifndef ROAM_V66
    if (event == QUICK_RETURN && data >= 0) {
        // The first switch completed. Return immediately, inside the hint window.
        if (side) remote.v4.sin_addr.s_addr = inet_addr("192.0.2.1");
        else connect_network_changed();
        data = exchange(half, &proof, 0, TIMER);
    } else if (event == MOVED && outage == 500 && data >= 0) {
        // A returns to its original address and cannot send until B finds it.
        // B must rotate off the newer, now stale return-path address.
        if (side) remote.v4.sin_addr.s_addr = inet_addr("192.0.2.1");
        else wait_for_peer = 1;
        int again;
        returned = exchange(half, &again, 0, TIMER) >= 0;
        wait_for_peer = 0;
    }
#endif
    connect_close();
    if (!child) _exit(0);
    int status;
    CHECK(waitpid(child, &status, 0) == child && !status, "roaming peer failed");
    int ok = returned && data >= 0 && (!event || event >= LOST_CHECK || proof <= 2 * rtt);
    if (silent) {
        if (event == QUIET) ok &= longest_gap >= NOTICE_MS;
        // Only every other check can reach a legacy peer: allow one whole check window.
        else ok &= proof <= (event == LEGACY ? PATH_CHECK_MS : RETRY_MS) + 2 * rtt;
    }
    if (event <= MOVED)
        printf("Roam %s: RTT=%d outage=%d event=%d verified=%d delivered=%d ms\n",
               ok ? "ok" : "FAIL", rtt, outage, event, proof, data);
    else {
        const char *cases[] = {"both-before", "both-after", "stale-first", "stale-last", "quick-return",
                               "lost-check", "cold-first", "cold-last", "quiet", "request", "burst",
                               "stale-request", "legacy"};
        fprintf(stderr, "Roam-case %s %s: RTT=%d outage=%d verified=%d delivered=%d ms\n",
                ok ? "ok" : "FAIL", cases[event-BOTH_BEFORE], rtt, outage, proof, data);
    }
    return ok;
}
static void test_roam(void) {
    // Xtrim #45/#46: short drops, lease expiry and a five-minute outage.
    const int rtts[] = {30, 100, 200};
    const int outages[] = {500, 7000, PATH_LEASE_MS + 1, 2 * PATH_LEASE_MS + 1000, 300000};
    int ok = 1;
    roaming = 1;
    now = 1;
    for (int event = TIMER; event <= MOVED; event++) {
        for (size_t r = 0; r < sizeof rtts / sizeof *rtts; r++)
            for (size_t d = 0; d < sizeof outages / sizeof *outages; d++) {
                ok &= roam_pair(rtts[r], outages[d], event);
            }
        // Optional reproducible sweep of the two outage ranges in issue #45.
        if (getenv("XTRIM_ROAM_SWEEP")) {
            uint32_t sequence = 45;
            for (int i = 0; i < 100; i++) {
                sequence = sequence * 1664525u + 1013904223u;
                int limit = i < 50 ? 20000 : 300000;
                ok &= roam_pair(rtts[i % 3], 500 + sequence % (limit - 499), event);
            }
        }
#ifdef ROAM_V66
        break; // No network event API in this version.
#endif
    }
#ifndef ROAM_V66
    for (size_t i = 0; i < sizeof rtts / sizeof *rtts; i++) {
        for (int event = BOTH_BEFORE; event <= BOTH_AFTER; event++)
            ok &= roam_pair(rtts[i], 500, event);
        for (int event = BOTH_BEFORE; event <= STALE_LAST; event++)
            ok &= roam_pair(rtts[i], PATH_LEASE_MS + 1, event);
        ok &= roam_pair(rtts[i], 500, QUICK_RETURN);
        ok &= roam_pair(rtts[i], 500, LOST_CHECK);
        for (int event = COLD_FIRST; event <= COLD_LAST; event++)
            ok &= roam_pair(rtts[i], PATH_LEASE_MS + 1, event);
        // While backing off, and again after the path lease has expired.
        for (int event = QUIET; event <= BURST; event++) {
            ok &= roam_pair(rtts[i], 4000, event);
            ok &= roam_pair(rtts[i], 18000, event); // the measured #50 outage
        }
        // The lease can end in the middle of the return check. The signed
        // address may also be stale while the last proven tuple still works.
        ok &= roam_pair(rtts[i], PATH_LEASE_MS - 3 * rtts[i] / 2, REQUEST);
        ok &= roam_pair(rtts[i], 18000, STALE_REQUEST);
        // A stall in one direction only: the peer keeps its proof and never asks us anew.
        ok &= roam_pair(rtts[i], 1700, LEGACY);
        ok &= roam_pair(rtts[i], 4000, LEGACY);
    }
#endif
#if !defined(ROAM_V66) && !defined(ROAM_V67)
    ok &= refused_uplinks();
#endif
    roaming = 0;
    CHECK(ok, "stale roster after network change");
}
