// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// Optional MQTT 3.1.1 clean session. Only non-retained QoS 0 address
// hints. The broker sees timing and topic names. Never send credentials,
// admission traffic or user data. Fail closed on unexpected framing.
#include <time.h>
typedef struct {
    uint8_t salt[32], body[sizeof(HintMessage)], tag[16];
} HintBox;
typedef struct {
    uint8_t type, length, hi, lo, topic[32];
    HintBox box;
} Publication;
_Static_assert(sizeof(Publication) - 2 < 128, "one-byte MQTT length");
typedef struct {
    int peer, fd, state, role, sent, used, received;
    enum { NO_QUESTION, NEEDS_ADDRESS, HAS_ADDRESS } reply;
    int64_t end, publish;
    uint64_t ticket_expiry;
    uint8_t challenge[16], echo[16];
    uint8_t secret[32], topic[32], in[sizeof(Publication)], out[sizeof(Publication)];
    int size;
} Channel;
static Channel channel[3 * PROVIDERS];
static int channels;
int signal_active(void) {
    for (int i = 0; i < channels; i++) if (channel[i].fd >= 0) return 1;
    return 0;
}
static void channel_stop(Channel *bus) {
    if (bus->fd >= 0) socket_close(bus->fd);
    axis_wipe(bus, sizeof *bus);
    bus->fd = -1;
}
void signal_stop(void) {
    while (channels) channel_stop(&channel[--channels]);
}
static int hint_box(Channel *bus, HintBox *box, HintMessage *hint, int seal) {
    uint8_t key[32], label[] = "AXIS hint 0";
    label[sizeof label - 2] += bus->role ^ !seal;
    if (seal) {
        randombytes(box->salt, sizeof box->salt);
        if (!bus->ticket_expiry) {
            // Pair traffic needs a fresh exchange even with skewed clocks.
            // Keep 128 fresh random bits per publication in the salt.
            memcpy(box->salt, bus->challenge, 16);
            memcpy(hint->v6, bus->echo, 16);
        }
    }
    axis_hmac(key, bus->secret, 32, label, sizeof label, box->salt, sizeof box->salt);
    axis_aead a;
    int ok = !axis_aead_init(&a, key);
    axis_wipe(key, sizeof key);
    if (!ok) return 0;
    if (seal)
        axis_aead_seal(&a, 0, bus->topic, 32, box->body, (uint8_t *)hint, sizeof *hint, box->tag);
    else
        ok = !axis_aead_open(&a, 0, bus->topic, 32, (uint8_t *)hint, box->body, sizeof *hint, box->tag);
    axis_aead_wipe(&a);
    return ok;
}
static void channel_start(Addr a, int peer, const uint8_t secret[32], int role, int64_t end, uint64_t ticket_expiry) {
    int fd = nonblock(socket(AF_INET, SOCK_STREAM, 0));
    if (fd < 0) return;
    if (!protect(fd, 0) || (connect(fd, &a.sa, addrsize(0)) && !socket_connecting())) {
        socket_close(fd);
        return;
    }
    Channel *bus = &channel[channels++];
    bus->peer = peer;
    bus->fd = fd;
    bus->role = role;
    bus->end = end;
    bus->ticket_expiry = ticket_expiry;
    randombytes(bus->challenge, sizeof bus->challenge);
    memcpy(bus->secret, secret, 32);
    uint8_t hash[32];
    char text[33];
    static const char domain[] = "AXIS address topic v1";
    // A fresh topic per ticket or pair admission. Truncate to 128 bits.
    axis_hmac(hash, secret, 32, domain, sizeof domain, NULL, 0);
    hex(text, hash, 16);
    memcpy(bus->topic, text, 32);
    const uint8_t hello[] = {16,12,0,4,'M','Q','T','T',4,2,0,0,0,0};
    memcpy(bus->out, hello, sizeof hello);
    bus->size = sizeof hello;
}
// No blocking reads, no input-dependent allocations. At most one frame
// per tick. Local and remote hints remain untrusted until path verification.
static int channel_tick(Channel *bus, const HintMessage *local, HintMessage *remote) {
    if (bus->fd < 0) return 0;
    int64_t t = millis();
    if (t >= bus->end) goto stop;
    if (bus->state == 2 && !bus->size && local && t >= bus->publish) {
        Publication p = {.type = 0x30, .length = sizeof p - 2, .lo = 32};
        memcpy(p.topic, bus->topic, 32);
        HintMessage msg = *local;
        uint64_t stamp = bus->ticket_expiry;
        for (int j = 0; j < 8; j++) msg.stamp[j] = stamp >> (8*j);
        if (!hint_box(bus, &p.box, &msg, 1)) goto stop;
        memcpy(bus->out, &p, sizeof p);
        bus->size = sizeof p;
        bus->publish = t + NOTICE_MS;
    }
    struct pollfd event = {bus->fd, bus->size ? POLLOUT : POLLIN, 0};
    if (poll(&event, 1, 0) <= 0) return 0;
    if (event.revents & (POLLERR | POLLHUP | POLLNVAL)) goto stop;
    if (bus->size) {
        int n = send(bus->fd, (char *)bus->out + bus->sent, bus->size - bus->sent, 0);
        if (n < 0 && socket_again()) return 0;
        if (n <= 0) goto stop;
        bus->sent += n;
        if (bus->sent == bus->size) bus->sent = bus->size = 0;
        return 0;
    }
    int size = bus->state == 0 ? 4 : bus->state == 1 ? 5 : (int)sizeof(Publication);
    int n = recv(bus->fd, (char *)bus->in + bus->used, size - bus->used, 0);
    if (n < 0 && socket_again()) return 0;
    if (n <= 0) goto stop;
    bus->used += n;
    if (bus->used < size) return 0;
    bus->used = 0;
    if (!bus->state) {
        if (memcmp(bus->in, (uint8_t[]){32,2,0,0}, 4)) goto stop;
        memcpy(bus->out, (uint8_t[]){130,37,0,1,0,32}, 6);
        memcpy(bus->out+6, bus->topic, 32);
        bus->out[38] = 0;
        bus->size = 39;
        bus->state++;
    } else if (bus->state == 1) {
        if (memcmp(bus->in, (uint8_t[]){144,3,0,1,0}, 5)) goto stop;
        bus->state++;
        fprintf(stderr, "Encrypted address channel ready\n");
    } else {
        Publication p;
        memcpy(&p, bus->in, sizeof p);
        if (p.type != 48 || p.length != sizeof p - 2 || p.hi || p.lo != 32 ||
            memcmp(p.topic, bus->topic, 32)) goto stop;
        HintMessage msg;
        if (!remote || bus->received || !hint_box(bus, &p.box, &msg, 0)) return 0;
        uint64_t stamp = 0, current = time(NULL);
        for (int j = 7; j >= 0; j--) stamp = stamp << 8 | msg.stamp[j];
        // An invitation already has a one-use secret and an expiry
        // checked by both ends. Do not require synchronized send times.
        if (bus->ticket_expiry) {
            if (stamp != bus->ticket_expiry || current >= stamp) return 0;
        } else {
            if (stamp) return 0;
            // Answer the first authenticated peer message on the next tick.
            // Further messages cannot reset the normal publication cadence.
            int offered = msg.mapped[0] || msg.mapped[1];
            if (bus->reply == NO_QUESTION) bus->publish = 0;
            bus->reply = offered ? HAS_ADDRESS : NEEDS_ADDRESS;
            memcpy(bus->echo, p.box.salt, 16);
            if (axis_ct_compare(msg.v6, bus->challenge, 16)) return 0;
            // Leave two opportunities to echo the peer's challenge.
            if (bus->end > t + 2 * NOTICE_MS) bus->end = t + 2 * NOTICE_MS;
            // An acknowledgement may precede the actual address. Keep
            // the same exchange open for the first nonempty hint.
            if (!offered) return 0;
        }
        *remote = msg;
        bus->received = 1;
        fprintf(stderr, "Authenticated address hint received\n");
        return 1;
    }
    return 0;
stop:
    channel_stop(bus);
    return 0;
}

static void start_channels(int peer, const uint8_t secret[32], int role, int64_t end, uint64_t expiry) {
    for (int i = 0; i < nbrokers && channels < (int)(sizeof channel / sizeof *channel); i++)
        channel_start(brokers[i], peer, secret, role, end, expiry);
}
void signal_start(const uint8_t secret[32], int role, int64_t end, uint64_t expiry) {
    signal_stop();
    start_channels(-1, secret, role, end, expiry);
}
int signal_tick(const HintMessage *local, HintMessage *remote) {
    for (int i = 0; i < channels; i++)
        if (channel_tick(&channel[i], local, remote)) return 1;
    return 0;
}
