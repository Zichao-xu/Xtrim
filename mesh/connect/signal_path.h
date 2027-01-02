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
// One connection to each service carries the conversations with every member, so their number
// costs no further connection. Without a public address every pair may have to meet here.
typedef struct {
    int fd, state, asked, sent, used, size; // asked: channels whose topic was subscribed to
    uint8_t in[sizeof(Publication)], out[OWN * sizeof(Publication)];
} Bus;
typedef struct {
    Bus *bus;
    int peer, open, listening, role, received;
    int blank; // it heard from us before we knew our address
    enum { NO_QUESTION, NEEDS_ADDRESS, HAS_ADDRESS } reply;
    int64_t end, publish;
    uint64_t ticket_expiry;
    uint8_t challenge[16], echo[16];
    uint8_t secret[32], topic[32];
} Channel;
static Bus buses[PROVIDERS];
static Channel channel[(SLOTS - 1) * PROVIDERS];
static int nbuses, channels;
// What the current exchange has shown, for the next lookup and the log.
enum { BROKER_ANSWERED = 1, STUN_ANSWERED = 2 };
enum { TCP_HINT = 1 }; // in the stamp of a member's message: its address for TCP. Up to v70 it is ignored
enum { SILENT, PRESENT, LOCATED };
enum { OFFERS = 3 }; // unanswered offers per service and NOTICE_MS, the load of the former neighbor exchange
static int answered;
static uint8_t met[SLOTS];
int signal_active(void) {
    for (int i = 0; i < channels; i++) if (channel[i].open) return 1;
    return 0;
}
static void bus_stop(Bus *bus) {
    for (int i = 0; i < channels; i++) if (channel[i].bus == bus) channel[i].open = 0;
    if (bus->fd >= 0) socket_close(bus->fd);
    axis_wipe(bus, sizeof *bus);
    bus->fd = -1;
}
void signal_stop(void) {
    while (nbuses) bus_stop(&buses[--nbuses]);
    axis_wipe(channel, channels * sizeof *channel);
    channels = 0;
}
static int hint_box(Channel *c, HintBox *box, HintMessage *hint, int seal) {
    uint8_t key[32], label[] = "AXIS hint 0";
    label[sizeof label - 2] += c->role ^ !seal;
    if (seal) {
        randombytes(box->salt, sizeof box->salt);
        if (!c->ticket_expiry) {
            // Pair traffic needs a fresh exchange even with skewed clocks.
            // Keep 128 fresh random bits per publication in the salt.
            memcpy(box->salt, c->challenge, 16);
            memcpy(hint->v6, c->echo, 16);
        }
    }
    axis_hmac(key, c->secret, 32, label, sizeof label, box->salt, sizeof box->salt);
    axis_aead a;
    int ok = !axis_aead_init(&a, key);
    axis_wipe(key, sizeof key);
    if (!ok) return 0;
    if (seal)
        axis_aead_seal(&a, 0, c->topic, 32, box->body, (uint8_t *)hint, sizeof *hint, box->tag);
    else
        ok = !axis_aead_open(&a, 0, c->topic, 32, (uint8_t *)hint, box->body, sizeof *hint, box->tag);
    axis_aead_wipe(&a);
    return ok;
}
static void bus_start(Addr a) {
    int fd = nonblock(socket(AF_INET, SOCK_STREAM, 0));
    if (fd < 0) return;
    if (!protect(fd, 0) || (connect(fd, &a.sa, addrsize(0)) && !socket_connecting())) {
        socket_close(fd);
        return;
    }
    Bus *bus = &buses[nbuses++];
    *bus = (Bus){.fd = fd};
    const uint8_t hello[] = {16,12,0,4,'M','Q','T','T',4,2,0,0,0,0};
    memcpy(bus->out, hello, sizeof hello);
    bus->size = sizeof hello;
}
static void start_buses(void) {
    for (int i = 0; i < nbrokers; i++) bus_start(brokers[i]);
}
static void channel_start(Bus *bus, int peer, const uint8_t secret[32], int role, int64_t end, uint64_t ticket_expiry) {
    Channel *c = &channel[channels++];
    *c = (Channel){.bus = bus, .peer = peer, .open = 1, .role = role, .end = end, .ticket_expiry = ticket_expiry};
    randombytes(c->challenge, sizeof c->challenge);
    memcpy(c->secret, secret, 32);
    uint8_t hash[32];
    char text[33];
    static const char domain[] = "AXIS address topic v1";
    // A fresh topic per ticket or pair admission. Truncate to 128 bits.
    axis_hmac(hash, secret, 32, domain, sizeof domain, NULL, 0);
    hex(text, hash, 16);
    memcpy(c->topic, text, 32);
}
static void bus_send(Bus *bus) {
    int n = send(bus->fd, (char *)bus->out + bus->sent, bus->size - bus->sent, 0);
    if (n < 0 && socket_again()) return;
    if (n <= 0) { bus_stop(bus); return; }
    bus->sent += n;
    if (bus->sent == bus->size) bus->sent = bus->size = 0;
}
// To a member with a path we only listen, and answer: it can lose that path and come back before
// we notice. After a move of ours everyone hears the new address.
static int announcing;
static int channel_due(const Channel *c) {
    return c->open && c->listening && !c->bus->size && millis() >= c->publish &&
           (c->peer < 0 || announcing || connect_rtt(c->peer) < 0 || (c->reply != NO_QUESTION && c->received < 2));
}
// One publication per address of ours. Up to v70 a member reads the first alone.
static void channel_publish(Channel *c, const HintMessage *local, int n) {
    for (int i = 0; i < n; i++) {
        Publication p = {.type = 0x30, .length = sizeof p - 2, .lo = 32};
        memcpy(p.topic, c->topic, 32);
        HintMessage msg = local[i];
        for (int j = 0; c->ticket_expiry && j < 8; j++) msg.stamp[j] = c->ticket_expiry >> (8*j);
        if (!hint_box(c, &p.box, &msg, 1)) { c->open = 0; c->bus->size = 0; return; }
        memcpy(c->bus->out + c->bus->size, &p, sizeof p);
        c->bus->size += sizeof p;
    }
    // A member that listens answers at once. Repeating an unanswered offer only helps one that
    // comes later, which also speaks first. So a longer list must not load the service more.
    int others = channels / nbuses;
    c->publish = millis() + NOTICE_MS * (c->reply == NO_QUESTION ? (others + OFFERS - 1) / OFFERS : 1);
    bus_send(c->bus);
}
// 1 with a hint that answers our own challenge: one per invitation, a bounded number per member.
static int channel_read(Channel *c, const Publication *p, HintMessage *remote) {
    HintMessage msg;
    if (!remote || (c->ticket_expiry && c->received) || !hint_box(c, (HintBox *)&p->box, &msg, 0)) return 0;
    uint64_t stamp = 0, current = time(NULL);
    for (int j = 7; j >= 0; j--) stamp = stamp << 8 | msg.stamp[j];
    // An invitation already has a one-use secret and an expiry
    // checked by both ends. Do not require synchronized send times.
    if (c->ticket_expiry) {
        if (stamp != c->ticket_expiry || current >= stamp) return 0;
    } else {
        if (stamp && stamp != TCP_HINT) return 0;
        // Answer the first authenticated peer message on the next tick.
        // Further messages cannot reset the normal publication cadence.
        // Port 0 offers the address alone. Up to v70 that reads as an empty answer.
        static const uint8_t none[6];
        int offered = memcmp(msg.mapped, none, 6) != 0;
        // Another challenge is a new start at the other end. Answer it at once as well: a member that
        // reconnects must not wait for the end of an exchange it took no part in.
        if (c->reply != NO_QUESTION && memcmp(c->echo, p->box.salt, 16)) c->reply = NO_QUESTION, c->received = 0;
        if (c->reply == NO_QUESTION) c->publish = 0;
        c->reply = offered ? HAS_ADDRESS : NEEDS_ADDRESS;
        if (met[c->peer] == SILENT) met[c->peer] = PRESENT;
        memcpy(c->echo, p->box.salt, 16);
        if (axis_ct_compare(msg.v6, c->challenge, 16) || c->received >= 4 * OFFERED) return 0;
        // An acknowledgement may precede the actual address. Keep
        // the same exchange open for the first nonempty hint.
        if (!offered) return 0;
        met[c->peer] = LOCATED;
    }
    *remote = msg;
    if (!c->received++) fprintf(stderr, "Authenticated address hint received\n");
    return 1;
}
// No blocking reads, no input-dependent allocations. The work per tick is bounded by our own
// list. Local and remote hints remain untrusted until path verification.
static Channel *bus_tick(Bus *bus, HintMessage *remote) {
    for (int steps = 4 * channels; steps && bus->fd >= 0; steps--) {
        for (; bus->state && !bus->size && bus->asked < channels; bus->asked++) {
            Channel *c = &channel[bus->asked];
            if (c->bus != bus || !c->open) continue;
            int id = bus->asked + 1;
            memcpy(bus->out, (uint8_t[]){130,37,id >> 8,id,0,32}, 6);
            memcpy(bus->out+6, c->topic, 32);
            bus->out[38] = 0;
            bus->size = 39;
        }
        struct pollfd event = {bus->fd, bus->size ? POLLOUT : POLLIN, 0};
        if (poll(&event, 1, 0) <= 0) return NULL;
        if (event.revents & (POLLERR | POLLHUP | POLLNVAL)) goto stop;
        if (bus->size) { bus_send(bus); continue; }
        int size = bus->used < 2 ? 2 : 2 + bus->in[1];
        if (size > (int)sizeof bus->in) goto stop;
        int n = recv(bus->fd, (char *)bus->in + bus->used, size - bus->used, 0);
        if (n < 0 && socket_again()) return NULL;
        if (n <= 0) goto stop;
        bus->used += n;
        if (bus->used < 2 || bus->used < 2 + bus->in[1]) continue;
        bus->used = 0;
        if (!bus->state) {
            if (memcmp(bus->in, (uint8_t[]){32,2,0,0}, 4)) goto stop;
            bus->state = 1;
        } else if (bus->in[0] == 144) {
            int id = bus->in[2] << 8 | bus->in[3];
            if (bus->in[1] != 3 || bus->in[4] || !id || id > bus->asked || channel[id-1].bus != bus) goto stop;
            channel[id-1].listening = 1;
            answered |= BROKER_ANSWERED;
            fprintf(stderr, "Encrypted address channel ready\n");
        } else {
            Publication p;
            memcpy(&p, bus->in, sizeof p);
            if (p.type != 48 || p.length != sizeof p - 2 || p.hi || p.lo != 32) goto stop;
            for (int i = 0; i < channels; i++) {
                Channel *c = &channel[i];
                if (c->bus != bus || !c->open || memcmp(p.topic, c->topic, 32)) continue;
                if (channel_read(c, &p, remote)) return c;
                break;
            }
        }
    }
    return NULL;
stop:
    bus_stop(bus);
    return NULL;
}
// Past their end, conversations close, and with the last of them its connection.
static void expire_channels(void) {
    int64_t t = millis();
    int used[PROVIDERS] = {0};
    for (int i = 0; i < channels; i++) {
        Channel *c = &channel[i];
        if (t >= c->end) c->open = 0;
        if (c->open) used[c->bus - buses] = 1;
    }
    for (int i = 0; i < nbuses; i++) if (!used[i] && buses[i].fd >= 0) bus_stop(&buses[i]);
}
static void start_channels(int peer, const uint8_t secret[32], int role, int64_t end, uint64_t expiry) {
    for (int i = 0; i < nbuses; i++) channel_start(&buses[i], peer, secret, role, end, expiry);
}
void signal_start(const uint8_t secret[32], int role, int64_t end, uint64_t expiry) {
    signal_stop();
    start_buses();
    start_channels(-1, secret, role, end, expiry);
}
int signal_tick(const HintMessage *local, HintMessage *remote) {
    expire_channels();
    for (int i = 0; local && i < channels; i++) if (channel_due(&channel[i])) channel_publish(&channel[i], local, 1);
    for (int i = 0; i < nbuses; i++) if (bus_tick(&buses[i], remote)) return 1;
    return 0;
}
