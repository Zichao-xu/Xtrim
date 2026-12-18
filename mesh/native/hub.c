#include "transport.h"

// Two independent controls: change only the source port or only the IP.
// Both sockets are local and send only to a verified return address.
static int alternate[2] = {-1, -1};
static UdpReport sources;
void filter_init(Addr primary) {
    // With a wildcard Mesh socket, let routing select the same local
    // address for the independent source-port test. The second-IP test
    // still requires a separate address with the original port available.
    if (options.automatic) {
        Addr a = {.v4.sin_family = AF_INET};
        socklen_t n = addrsize(0);
        int fd = nonblock(socket(AF_INET, SOCK_DGRAM, 0));
        if (fd < 0) return;
        if (bind(fd, &a.sa, n) || getsockname(fd, &a.sa, &n)) { socket_close(fd); return; }
        alternate[0] = fd;
        memcpy(sources.other_port, port(&a), 2);
        return;
    }
    Addr other = primary;
    CHECK(primary.sa.sa_family == AF_INET &&
          inet_pton(AF_INET, options.filter_ip, ipbytes(&other)) == 1 &&
          valid_address(&other) && !same_ip(&primary, &other), "expected a second local IPv4");
    *port(&primary) = 0;
    for (int i = 0; i < 2; i++) {
        Addr *a = i ? &other : &primary;
        socklen_t n = addrsize(0);
        int fd = alternate[i] = nonblock(socket(AF_INET, SOCK_DGRAM, 0));
        CHECK(fd >= 0 && !bind(fd, &a->sa, n) && !getsockname(fd, &a->sa, &n),
              "cannot bind diagnostic source");
    }
    memcpy(sources.other_port, port(&primary), 2);
    memcpy(sources.other_ip, ipbytes(&other), 4);
}
void filter_tag(uint8_t *out, int peer, const uint8_t *token, int source) {
    uint8_t msg[37] = "AXF4";
    msg[4] = source;
    memcpy(msg + 5, token, 32);
    tag(out, peer, msg, sizeof msg);
}
// Report the previous observation on the encrypted stream before the
// next challenge. The first report only establishes the source tuple.
static void report(Stream *s, Observation *o) {
    UdpReport data = sources;
    if (o->issued) data.status = UDP_UNSEEN;
    if (o->observed) data.status = UDP_SEEN;
    if (o->confirmed) {
        data.status = UDP_CONFIRMED;
        memcpy(data.external, ipbytes(&o->address), 4);
    }
    data.tested = o->tested;
    queue(s, 'D', &data, sizeof data);
    memset(o, 0, sizeof *o);
}
Stream *online(int id) {
    if (id < 0)
        return NULL;
    for (int i = 1; i < slots; i++)
        if (streams[i].active && !streams[i].fail && streams[i].peer == id)
            return &streams[i];
    return NULL;
}
static void announce(Stream *dst, int id, const uint8_t *boot) {
    uint8_t data[48];
    memcpy(data, members[id].key, 32);
    memcpy(data + 32, boot, 16);
    queue(dst, 'N', data, sizeof data);
}
static void login(Stream *s, uint8_t *b, size_t n) {
    if (n != 49 + AXIS_DSA_SIG || *b != 'A') {
        s->fail = 1;
        return;
    }
    int id = lookup(b + 1);
    if (id < 0 || id == local_id || memcmp(s->remote->hs.pub, members[id].key, 32)) {
        s->fail = 1;
        return;
    }
    uint8_t msg[sizeof(DOMAIN) - 1 + 32 + 32 + 48 + 32] = DOMAIN;
    uint8_t *q = msg + sizeof(DOMAIN) - 1;
    memcpy(q, digest, 32);
    memcpy(q + 32, s->challenge, 32);
    memcpy(q + 64, b + 1, 48);
    memcpy(q + 112, s->binding, 32);
    if (axis_dsa_verify(b + 49, msg, sizeof msg, "AXIS member login v4", network->nodes[id].auth.pk)) {
        s->fail = 1;
        return;
    }
    if (options.share && strcmp(inet_ntoa(s->address.v4.sin_addr), network->nodes[id].ip)) {
        s->fail = 1;
        return;
    }
    Stream *old = online(id);
    if (old)
        old->fail = 1;
    s->peer = id;
    memcpy(s->instance, b + 33, 16);
    uint8_t hash[32], proof[AXIS_DSA_SIG];
    axis_sha3(hash, msg, sizeof msg);
    if (axis_dsa_sign(proof, hash, 32, "AXIS hub login v4", identity_key->sk)) {
        s->fail = 1;
        return;
    }
    queue(s, 'Y', proof, sizeof proof);
    if (local_id >= 0) {
        available(id, s->instance);
        announce(s, local_id, instance);
    }
    for (int i = 0; i < network->count; i++) {
        Stream *other = online(i);
        if (other && i != id) {
            announce(other, id, s->instance);
            announce(s, i, other->instance);
        }
    }
}
void hub_frame(Stream *s, uint8_t *b, size_t n) {
    if (s->peer < 0) {
        login(s, b, n);
        return;
    }
    if (*b == 'M' && n == 7) {
        if (options.check_udp && (b[5] || b[6])) {
            memcpy(s->mapped, b + 1, 6);
            s->mapped_until = now + 3000;
        }
        return;
    }
    if (*b == 'W' && n == 33) {
        Stream *dst = online(lookup(b + 1));
        if (dst && dst->mapped_until > now && now >= dst->refresh_after) {
            dst->refresh_after = now + 3000;
            dst->mapped_until = 0;
            queue(dst, 'W', NULL, 0);
        }
        return;
    }
    if (*b == 'K' && n == 1) {
        if (now < s->issued)
            return;
        s->issued = now + 500;
        for (int f = 0; f < 2; f++)
            if (udp[f] >= 0) {
                Observation *o = &s->obs[f];
                if (!f && options.check_udp) report(s, o);
                randombytes(o->token, 32);
                o->issued = 1;
                queue(s, f ? '6' : 'K', o->token, 32);
            }
    } else if (*b == 'U' && n == 33) {
        // Only authenticated clients can return the challenge sent to their UDP address.
        for (int f = 0; f < 2; f++) {
            Observation *o = &s->obs[f];
            if (!o->observed || axis_ct_compare(o->proof, b + 1, 32))
                continue;
            o->observed = 0;
            if (!f && options.check_udp) {
                o->confirmed = 1;
                for (int k = 0; k < 2 && alternate[k] >= 0; k++) {
                    uint8_t proof[32];
                    filter_tag(proof, s->peer, o->token, k);
                    if (sendto(alternate[k], proof, sizeof proof, 0, &o->address.sa, addrsize(0)) == sizeof proof)
                        o->tested |= 1u << k;
                }
            }
            uint8_t endpoint[50];
            int len = f ? 16 : 4;
            memcpy(endpoint, members[s->peer].key, 32);
            memcpy(endpoint + 32, ipbytes(&o->address), len);
            memcpy(endpoint + 32 + len, port(&o->address), 2);
            int mapped = !f && s->mapped_until > now && !memcmp(s->mapped, endpoint + 32, 4);
            if (mapped) memcpy(endpoint + 36, s->mapped + 4, 2);
            if (local_id >= 0 && !options.automatic) advertise(s->peer, f, endpoint + 32, 0);
            for (int j = 0; j < network->count; j++) {
                Stream *to = online(j);
                if (to && to != s)
                    queue(to, f ? 'V' : mapped ? 'M' : 'E', endpoint, 34 + len);
            }
            return;
        }
    } else if ((*b == 'F' && n > 33 && n <= 2081) || (*b == 'X' && n > 61 && n <= 1085)) {
        int id = lookup(b + 1);
        if (id >= 0 && id == local_id && *b == 'F') {
            deliver(s->peer, b + 33, n - 33);
            return;
        }
        Stream *dst = online(id);
        if (dst && dst != s) {
            memcpy(b + 1, members[s->peer].key, 32);
            if (*b == 'X') {
                memset(b + 33, 0, 4);
                Addr a;
                if (options.automatic && options.share) {
                    if (observed_peer(s->peer, 0, &a)) memcpy(b + 33, ipbytes(&a), 4);
                } else if (!s->f) memcpy(b + 33, ipbytes(&s->address), 4);
            }
            queue(dst, b[0], b + 1, n - 1);
        }
    } else
        s->fail = 1;
}
static int observation_source(Stream *s, int f, Addr *addr) {
    Addr a;
    if (options.automatic) return observed_peer(s->peer, f, &a) && same_ip(&a, addr);
    return f != s->f || same_ip(&s->address, addr);
}
void hub_udp(int f, Addr *addr, uint8_t *b, size_t n) {
    if (!f && n == 33 && options.check_udp && (*b == 5 || *b == 15)) {
        for (int i = 1; i < slots; i++) {
            Stream *s = streams + i;
            if (!s->active || s->peer < 0 || s->due || !observation_source(s, 0, addr) ||
                !s->issued || axis_ct_compare(b + 1, s->obs[0].token, 32)) continue;
            uint8_t ack[32];
            filter_tag(ack, s->peer, b + 1, 2);
            filter_tag(s->delayed, s->peer, b + 1, *b);
            s->idle_addr = *addr;
            s->due = now + 1000 * *b;
            send_udp(0, addr, ack, sizeof ack);
            return;
        }
    }
    if (n != 32 || !valid_address(addr) || !*port(addr))
        return;
    for (int i = 1; i < slots; i++) {
        Stream *s = streams + i;
        Observation *o = &s->obs[f];
        if (!s->active || s->fail || s->peer < 0 || !o->issued || axis_ct_compare(b, o->token, 32))
            continue;
        if (!observation_source(s, f, addr))
            return;
        o->issued = 0;
        o->observed = 1;
        o->address = *addr;
        randombytes(o->proof, 32);
        send_udp(f, addr, o->proof, 32);
        return;
    }
}
