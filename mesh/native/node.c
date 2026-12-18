#include "transport.h"

// Retain the Python preview's bounded probe cadence and authenticated path lease.
enum { INTERVAL = 350, LEASE = 15000, DEADLINE = 3 * INTERVAL };
typedef struct {
    Addr announced, endpoint, pending, last;
    uint8_t nonce[32], extra[32];
    int64_t expires, deadline, probe, next_hint, pending_until, sent;
    uint64_t received, seq;
    int outstanding, answers, misses;
    double rtt, loss;
} Path;
typedef struct {
    int fd, known, active;
    char hint[32];
    uint8_t boot[16];
    Path paths[2];
} Link;
static Link links[LIMIT];
static int64_t refresh;

int tunnel_fd(int i) { return links[i].fd; }
static struct sockaddr_in tunnel;

static void inject(Link *l, const uint8_t *data, size_t n) {
    sendto(l->fd, data, n, 0, (const struct sockaddr *)&tunnel, sizeof tunnel);
}
void node_init(void) {
    tunnel.sin_family = AF_INET;
    tunnel.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    tunnel.sin_port = htons(42100);
    for (int i = 0; i < network->count; i++) {
        Link *l = links + i;
        l->active = -1;
        l->fd = -1;
        if (i == local_id)
            continue;
        // Data lanes can use different source ports. A connected UDP
        // socket would discard them before Mesh could forward ciphertext.
        struct sockaddr_in dst = tunnel;
        dst.sin_port = 0;
        int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        socklen_t len = sizeof dst;
        CHECK(fd >= 0 && !bind(fd, (struct sockaddr *)&dst, len) &&
                  !getsockname(fd, (struct sockaddr *)&dst, &len),
              "cannot open tunnel bridge");
        l->fd = fd;
        snprintf(l->hint, sizeof l->hint, "127.0.0.1:%u", ntohs(dst.sin_port));
        install(network->nodes + i, i, l->hint, 0);
    }
}
static void select_path(int i) {
    Link *l = links + i;
    int best = -1;
    double score[2] = {-1, -1};
    for (int f = 0; f < 2; f++) {
        Path *p = l->paths + f;
        if (now >= p->deadline || now >= p->expires)
            continue;
        score[f] = p->rtt + 1000 * p->loss;
        if (best < 0 || score[f] < score[best])
            best = f;
    }
    if (best == l->active)
        return;
    if (best >= 0 && l->active >= 0 && score[l->active] >= 0) {
        double gain = score[l->active] - score[best];
        if (gain < 5 || gain < score[l->active] * 0.2)
            return;
    }
    l->active = best;
    const char *ip = network->nodes[i].ip;
    if (best < 0)
        printf("%s %s\n", ip, streams->active && streams->peer >= 0 ? "relay" : "waiting");
    else
        printf("%s IPv%d %.2f ms direct\n", ip, best ? 6 : 4, l->paths[best].rtt);
}
void outgoing(int i) {
    Link *l = links + i;
    for (int j = 0; j < 64; j++) {
        uint8_t b[32 + 2049];
        struct sockaddr_in from;
        socklen_t size = sizeof from;
        ssize_t n = recvfrom(l->fd, b + 32, 2049, 0, (struct sockaddr *)&from, &size);
        if (n <= 0)
            return;
        if (n > 2048 || from.sin_addr.s_addr != tunnel.sin_addr.s_addr) continue;
        if (from.sin_port != tunnel.sin_port) {
            uint32_t index;
            if (axis_peek_index(b + 32, n, &index) || !b[32 + 15] || b[32 + 15] >= AXIS_LANES)
                continue;
        }
        if (l->active >= 0)
            send_udp(l->active, &l->paths[l->active].endpoint, b + 32, n);
        else if (streams->peer >= 0) {
            memcpy(b, members[i].key, 32);
            queue(streams, 'F', b, n + 32);
        }
    }
}
// Each proof covers the exact policy bytes via their digest.
static size_t prefix(uint8_t *out) {
    memcpy(out, DOMAIN, sizeof(DOMAIN) - 1);
    memcpy(out + sizeof(DOMAIN) - 1, digest, 32);
    return sizeof(DOMAIN) - 1 + 32;
}
static void authenticate(Stream *s, uint8_t *challenge) {
    uint8_t data[48 + AXIS_DSA_SIG], msg[192];
    size_t o = prefix(msg);
    memcpy(data, members[local_id].key, 32);
    memcpy(data + 32, instance, 16);
    memcpy(msg + o, challenge, 32);
    memcpy(msg + o + 32, data, 48);
    memcpy(msg + o + 80, s->binding, 32);
    CHECK(!axis_dsa_sign(data + 48, msg, o + 112, "AXIS member login v4", identity_key->sk),
          "login signature failed");
    axis_sha3(s->challenge, msg, o + 112);
    queue(s, 'A', data, sizeof data);
}
static void advertise(int i, int f, uint8_t *data) {
    Addr a = {0};
    a.sa.sa_family = family(f);
    int len = f ? 16 : 4;
    memcpy(ipbytes(&a), data, len);
    memcpy(port(&a), data + len, 2);
    if (!*port(&a) || !valid_address(&a) || equal(&a, hubs + f) || udp[f] < 0)
        return;
    for (int j = 0; j < network->count; j++) {
        if (!f && !strcmp(network->nodes[j].ip, inet_ntoa(a.v4.sin_addr)))
            return;
        Path *other = &links[j].paths[f];
        if (i != j && other->expires > now && equal(&a, &other->endpoint))
            return;
    }
    Path *p = &links[i].paths[f];
    if (!equal(&a, &p->announced) || now >= p->expires) {
        p->announced = p->endpoint = a;
        p->deadline = p->probe = p->pending_until = p->outstanding = p->misses = 0;
        p->rtt = p->loss = 0;
    }
    p->expires = now + LEASE;
    select_path(i);
}
void node_frame(Stream *s, uint8_t *b, size_t n) {
    if (s->peer < 0) {
        if (s->peer == -1 && n == 33 && *b == 'H') {
            authenticate(s, b + 1);
            s->peer = -2;
            return;
        }
        if (s->peer != -2 || n != 1 + AXIS_DSA_SIG || *b != 'Y' ||
            axis_dsa_verify(b + 1, s->challenge, 32, "AXIS hub login v4",
                            network->nodes[network->count].auth.pk)) {
            s->fail = 1;
            return;
        }
        s->peer = local_id;
        refresh = 0;
        puts("Hub connected");
        return;
    }
    if ((*b == 'K' || *b == '6') && n == 33) {
        int f = *b == '6';
        if (!relay && hubs[f].sa.sa_family)
            send_udp(f, hubs + f, b + 1, 32);
        return;
    }
    if (n < 33)
        return;
    int i = lookup(b + 1);
    if (i < 0 || i == local_id)
        return;
    Link *l = links + i;
    if (*b == 'N' && n == 49) {
        if (!l->known || memcmp(l->boot, b + 33, 16)) {
            if (l->known)
                install(network->nodes + i, i, l->hint, 1);
            memcpy(l->boot, b + 33, 16);
            l->known = 1;
            memset(l->paths, 0, sizeof l->paths);
            l->active = -1;
            printf("%s available via relay\n", network->nodes[i].ip);
        } else if (l->active < 0)
            printf("%s available via relay\n", network->nodes[i].ip);
    } else if (*b == 'F' && l->known && n > 33 && n <= 2081)
        inject(l, b + 33, n - 33);
    else if (!relay && l->known && ((*b == 'E' && n == 39) || (*b == 'V' && n == 51)))
        advertise(i, *b == 'V', b + 33);
}
static void probe(int i, int f, Path *p) {
    uint8_t b[92], msg[192];
    if (p->outstanding)
        p->loss = 0.8 * p->loss + 0.2;
    p->outstanding = 1;
    p->sent = now;
    p->answers = 0;
    p->misses++;
    p->probe = now + (p->misses >= 10 ? 5000 : INTERVAL);
    randombytes(p->nonce, 32);
    if (p->misses % 2) {
        memcpy(b, "AXP3", 4);
        memcpy(b + 4, p->nonce, 32);
        send_udp(f, &p->endpoint, b, 36);
    } else {
        memcpy(b, "AXH3", 4);
        memcpy(b + 4, instance, 16);
        p->seq++;
        for (int k = 0; k < 8; k++)
            b[27 - k] = (uint8_t)(p->seq >> (k * 8));
        memcpy(b + 28, p->nonce, 32);
        size_t o = prefix(msg);
        memcpy(msg + o, links[i].boot, 16);
        memcpy(msg + o + 16, b, 60);
        tag(b + 60, i, msg, o + 76);
        send_udp(f, &p->endpoint, b, sizeof b);
    }
}
void node_tick(void) {
    if (!relay)
        stun_tick();
    if (streams->active && streams->peer >= 0 && now >= refresh) {
        queue(streams, 'K', NULL, 0);
        refresh = now + 1000;
    }
    if (relay)
        return;
    for (int i = 0; i < network->count; i++)
        if (links[i].known) {
            select_path(i);
            for (int f = 0; f < 2; f++) {
                Path *p = &links[i].paths[f];
                if (now < p->expires && now >= p->probe)
                    probe(i, f, p);
            }
        }
}
static void answer(int i, int f, Path *p, const uint8_t *nonce) {
    if (p->answers >= 3)
        return;
    p->answers++;
    uint8_t msg[128], out[68];
    size_t o = prefix(msg);
    memcpy(msg + o, members[i].key, 32);
    memcpy(msg + o + 32, nonce, 32);
    memcpy(out, "AXR3", 4);
    memcpy(out + 4, nonce, 32);
    tag(out + 36, i, msg, o + 64);
    send_udp(f, &p->endpoint, out, sizeof out);
}
static void hint(int i, int f, Path *p, Addr *addr, const uint8_t *b) {
    if (now < p->next_hint || memcmp(links[i].boot, b + 4, 16))
        return;
    uint64_t seq = 0;
    for (int j = 0; j < 8; j++)
        seq = (seq << 8) | b[20 + j];
    if (seq <= p->received)
        return;
    p->next_hint = now + INTERVAL;
    uint8_t msg[192];
    size_t o = prefix(msg);
    memcpy(msg + o, instance, 16);
    memcpy(msg + o + 16, b, 60);
    if (!valid_tag(b + 60, i, msg, o + 76))
        return;
    p->received = seq;
    if (equal(addr, &p->endpoint)) {
        answer(i, f, p, b + 28);
        return;
    }
    // A new source port still needs a fresh, authenticated round trip.
    if (now < p->deadline)
        return;
    uint8_t challenge[36];
    memcpy(challenge, "AXP3", 4);
    randombytes(p->extra, 32);
    memcpy(challenge + 4, p->extra, 32);
    p->pending = *addr;
    p->pending_until = now + DEADLINE;
    send_udp(f, addr, challenge, sizeof challenge);
}
static void reply(int i, int f, Path *p, Addr *addr, const uint8_t *b, int alt) {
    if (alt ? (now >= p->pending_until || now < p->deadline || !equal(addr, &p->pending))
            : !p->outstanding)
        return;
    if (memcmp(b + 4, alt ? p->extra : p->nonce, 32))
        return;
    uint8_t msg[128];
    size_t o = prefix(msg);
    memcpy(msg + o, members[local_id].key, 32);
    memcpy(msg + o + 32, b + 4, 32);
    if (!valid_tag(b + 36, i, msg, o + 64))
        return;
    if (alt) {
        p->endpoint = *addr;
        printf("%s verified peer-reflexive port\n", network->nodes[i].ip);
    } else {
        double sample = now - p->sent;
        p->rtt = p->rtt ? 0.75 * p->rtt + 0.25 * sample : sample;
        p->loss *= 0.8;
    }
    if (p->last.sa.sa_family && !equal(&p->last, addr))
        printf("%s verified endpoint change\n", network->nodes[i].ip);
    p->last = *addr;
    p->misses = p->outstanding = 0;
    p->pending_until = 0;
    p->deadline = now + DEADLINE;
    p->expires = now + LEASE;
    p->probe = p->sent + INTERVAL;
    select_path(i);
}
void node_udp(int f, Addr *a, uint8_t *b, size_t n) {
    if (!f && stun_receive(a, b, n))
        return;
    if (equal(a, hubs + f)) {
        if (n == 32 && streams->peer >= 0)
            queue(streams, 'U', b, 32);
        return;
    }
    if (!*port(a) || n < 4)
        return;
    int exact = -1;
    for (int i = 0; i < network->count; i++) {
        Path *p = &links[i].paths[f];
        if (now < p->expires && equal(a, &p->endpoint)) {
            exact = i;
            break;
        }
    }
    for (int i = 0; i < network->count; i++) {
        Path *p = &links[i].paths[f];
        if (now >= p->expires || !same_ip(a, &p->endpoint) || (exact >= 0 && exact != i))
            continue;
        if (n == 92 && !memcmp(b, "AXH3", 4))
            hint(i, f, p, a, b);
        else if (n == 68 && !memcmp(b, "AXR3", 4))
            reply(i, f, p, a, b, exact != i);
        else if (exact == i) {
            if (n == 36 && !memcmp(b, "AXP3", 4))
                answer(i, f, p, b + 4);
            else if (b[0] >= 1 && b[0] <= 6)
                inject(links + i, b, n);
        }
    }
}
