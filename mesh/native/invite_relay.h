// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// One consenting helper can carry one encrypted admission at a time.
// Registration comes through a signed member's tunnel. The helper never
// receives the ticket, issues membership, or dials a caller-selected target.
enum { ASSIST_PORT = HUB_PORT + 1 };
typedef struct {
    uint8_t challenge[32], route[32], until[8], helper[32], sig[AXIS_DSA_SIG];
} Registration;
static const char registration_domain[] = "AXIS admission relay v6";
static void route_key(uint8_t key[32], const Ticket *t) {
    axis_hmac(key, t->secret, 32, registration_domain, sizeof registration_domain, t->until, 8);
}
static void proof(uint8_t out[32], const uint8_t key[32], const uint8_t nonce[32]) {
    axis_hmac(out, key, 32, registration_domain, sizeof registration_domain, nonce, 32);
}
static int dial(Addr a) {
    int f = a.sa.sa_family == AF_INET6;
    int fd = nonblock(socket(family(f), SOCK_STREAM, 0));
    if (fd >= 0 && connect(fd, &a.sa, addrsize(f)) && !socket_connecting()) {
        socket_close(fd);
        return -1;
    }
    return fd;
}
static int register_invite(Ticket *t, const SigningKey *admin) {
    struct stat st;
    if (lstat("invite-helper", &st) || !S_ISREG(st.st_mode) || st.st_size != 65) return -1;
    char key[65];
    int fd = input("invite-helper", 1);
    if (fd < 0) return -1;
    int n = read(fd, key, sizeof key);
    close(fd);
    if (n != (int)sizeof key) return -1;
    int i = 0;
    while (i < b.p.count && memcmp(key, b.p.nodes[i].key, sizeof key)) i++;
    if (i == b.p.count) return -1;
    Addr a = {.v4 = member_addr(i)};
    *port(&a) = htons(ASSIST_PORT);
    fd = dial(a);
    if (fd < 0) return -1;
    Registration r;
    uint64_t end = expiry(t);
    unhex(r.helper, key);
    route_key(r.route, t);
    memcpy(r.until, t->until, 8);
    int ok = transfer(fd, r.challenge, 32, 0, end) &&
             !axis_dsa_sign(r.sig, &r, offsetof(Registration, sig), registration_domain, admin->sk) &&
             transfer(fd, &r, sizeof r, 1, end) && transfer(fd, &t->via, sizeof t->via, 0, end);
    axis_wipe(&r, sizeof r);
    if (ok) return fd;
    memset(&t->via, 0, sizeof t->via);
    socket_close(fd);
    return -1;
}
enum { IDLE, CHALLENGE, REGISTER, ADDRESS, WAIT, NONCE, AUTH, REQUEST, FORWARD, RESPONSE, RETURN };
static struct {
    int stage, owner, client, external[2];
    int64_t deadline;
    size_t used;
    Registration reg;
    Hints hints;
    uint8_t nonce[32], expected[32];
    Request request;
    uint64_t until;
} bridge;
static int advance(int fd, void *buf, size_t len, int write_side) {
    char *p = (char *)buf + bridge.used;
    int n = write_side ? send(fd, p, len - bridge.used, 0) : recv(fd, p, len - bridge.used, 0);
    if (n < 0 && socket_again()) return 0;
    if (n <= 0) { bridge.deadline = 0; return 0; }
    bridge.used += n;
    if (bridge.used < len) return 0;
    bridge.used = 0;
    bridge.stage++;
    bridge.deadline = now + 5000;
    return 1;
}
static void close_bridge(void) {
    if (bridge.stage) {
        socket_close(bridge.owner);
        if (bridge.client >= 0) socket_close(bridge.client);
        for (int f = 0; f < 2; f++) if (bridge.external[f] >= 0) socket_close(bridge.external[f]);
    }
    axis_wipe(&bridge, sizeof bridge);
}
static void relay_tick(void) {
    static int listener = -1;
    if (listener < 0) {
        Addr a = {.v4 = member_addr(current)};
        *port(&a) = htons(ASSIST_PORT);
        listener = listen_on(a);
        CHECK(listener >= 0, "cannot bind invitation relay on member address");
    }
    if (!bridge.stage) {
        struct sockaddr_in a;
        socklen_t n = sizeof a;
        int fd = nonblock(accept(listener, (struct sockaddr *)&a, &n));
        if (fd < 0) return;
        int i = member_index(&b.p, inet_ntoa(a.sin_addr));
        if (i < 0 || i == current) { socket_close(fd); return; }
        bridge.owner = fd;
        bridge.client = bridge.external[0] = bridge.external[1] = -1;
        randombytes(bridge.nonce, 32);
        bridge.stage = CHALLENGE;
        bridge.deadline = now + 5000;
    }
    // An interrupted, unauthenticated connection must not consume the offer.
    if (now >= bridge.deadline && bridge.stage >= NONCE && bridge.stage <= AUTH) {
        socket_close(bridge.client);
        bridge.client = -1;
        bridge.stage = WAIT;
        bridge.used = 0;
        bridge.deadline = now + 5000;
    }
    if (now >= bridge.deadline || (bridge.stage >= ADDRESS && (uint64_t)time(NULL) >= bridge.until)) {
        close_bridge();
        return;
    }
    int owner = bridge.owner, client = bridge.client;
    Registration *r = &bridge.reg;
    switch (bridge.stage) {
    case CHALLENGE: advance(owner, bridge.nonce, 32, 1); break;
    case REGISTER:
        if (!advance(owner, r, sizeof *r, 0)) break;
        if (memcmp(r->challenge, bridge.nonce, 32) || memcmp(r->helper, members[current].key, 32) ||
            axis_dsa_verify(r->sig, r, offsetof(Registration, sig), registration_domain, b.p.admin)) {
            close_bridge();
            break;
        }
        for (int j = 7; j >= 0; j--) bridge.until = (bridge.until << 8) | r->until[j];
        gather_hints(&bridge.hints);
        for (int f = 0; f < 2; f++) {
            Addr a = {0};
            a.sa.sa_family = family(f);
            uint8_t *ip = f ? bridge.hints.v6 : bridge.hints.v4;
            memcpy(ipbytes(&a), ip, f ? 16 : 4);
            *port(&a) = htons(ASSIST_PORT);
            if (valid_address(&a) && (bridge.external[f] = listen_on(a)) < 0)
                memset(ip, 0, f ? 16 : 4);
        }
        if (bridge.external[0] < 0 && bridge.external[1] < 0) close_bridge();
        break;
    case ADDRESS: advance(owner, &bridge.hints, sizeof bridge.hints, 1); break;
    case WAIT: {
        char x;
        int n = recv(owner, &x, 1, MSG_PEEK);
        if (n >= 0 || !socket_again()) { close_bridge(); break; }
        bridge.deadline = now + 5000;
        for (int f = 0; f < 2; f++) {
            if (bridge.external[f] < 0) continue;
            bridge.client = nonblock(accept(bridge.external[f], NULL, NULL));
            if (bridge.client < 0) continue;
            randombytes(bridge.nonce, 32);
            proof(bridge.expected, r->route, bridge.nonce);
            bridge.stage = NONCE;
            break;
        }
        break;
    }
    case NONCE: advance(client, bridge.nonce, 32, 1); break;
    case AUTH:
        if (advance(client, bridge.nonce, 32, 0) && axis_ct_compare(bridge.nonce, bridge.expected, 32)) {
            socket_close(client);
            bridge.client = -1;
            bridge.stage = WAIT;
        }
        break;
    case REQUEST: advance(client, &bridge.request, DIRECT_REQUEST, 0); break;
    case FORWARD: advance(owner, &bridge.request, DIRECT_REQUEST, 1); break;
    case RESPONSE: advance(owner, &box, sizeof box, 0); break;
    case RETURN:
        if (advance(client, &box, sizeof box, 1)) {
            puts("Delivered encrypted invitation response");
            close_bridge();
        }
    }
}
