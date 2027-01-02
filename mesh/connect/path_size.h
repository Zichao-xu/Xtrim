// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#pragma once
// Xtrim outer UDP transport only. The AXIS record is opaque and must
// reach receive() intact. Size controls never renew a peer's path proof.
enum {
    SMALL_WIRE = AXIS_HS1_LEN, // fits the IPv6 minimum MTU with UDP
    MAX_WIRE = 2048,          // Connect's existing maximum datagram
    SIZE_HEADER = 4 + 16 + 2, // kind, random challenge, tested UDP length
    PART_HEADER = 4 + 8 + 2,  // kind and half, record ID, complete length
    SIZE_TAG = 32,
    // The pinned AXIS HMAC API reserves one SHA3-256 rate block (136
    // bytes) in its 2048-byte scratch space. Only the probe body goes
    // through that API. Keep the data record limit independent.
    MAX_PROBE = 2048 - 136 + SIZE_TAG
};
_Static_assert(SMALL_WIRE < MAX_PROBE && MAX_PROBE <= MAX_WIRE, "probe size range");
_Static_assert(PART_HEADER + MAX_WIRE/2 + SIZE_TAG <= SMALL_WIRE, "two outer writes suffice");
typedef struct {
    uint64_t route;
    int64_t missed, impaired;
    int64_t next, due, answer_until, small_until, full_until;
    unsigned replies, trial, largest, misses;
    uint8_t challenge[16];
    int small_ok, limited;
} WireSize;

// Two separate missed proof rounds in a lease. One late reply is not enough.
// A clean lease retires the evidence, even if repair itself is still running.
static inline void size_loss(WireSize *s) {
    if (s->missed && now - s->missed < LEASE && now - s->missed >= INTERVAL/2)
        s->impaired = now + LEASE;
    s->missed = now;
}

// Allocate only after a validated part. Fixed slots and fixed lifetimes
// bound memory even under loss and reordering. A path change discards them.
typedef struct {
    uint8_t id[8], data[MAX_WIRE];
    int64_t until;
    unsigned size, have;
} Half;
static Half *halves[SLOTS][FAMILIES];
static void size_clear(int i, int f, WireSize *s) {
    free(halves[i][f]);
    halves[i][f] = NULL;
    memset(s, 0, sizeof *s);
}
static unsigned size_read(const uint8_t *b) { return b[0]*256u + b[1]; }
static void size_write(uint8_t *b, unsigned size) { b[0] = size >> 8; b[1] = size; }

// A full-size challenge is no larger than an actual outgoing record.
// Require two missed large checks with successful small controls.
// Old peers ignore both, so they always receive the original wire format.
static void size_test(int i, int f, Addr *a, WireSize *s, size_t n, double rtt) {
    if (n <= SMALL_WIRE || n > MAX_WIRE) return;
    if (n > MAX_PROBE) n = MAX_PROBE;
    if (s->limited && now >= s->small_until) s->limited = 0;
    if (n > s->largest) {
        s->largest = (unsigned)n;
        s->full_until = 0;
    }
    if (now < s->next || s->due) return;
    uint8_t b[MAX_PROBE] = "XMS1";
    randombytes(s->challenge, sizeof s->challenge);
    memcpy(b+4, s->challenge, sizeof s->challenge);
    s->trial = s->largest;
    // Bound the retry by the existing path deadline. On a local link
    // leave a full probe interval, even when the measured RTT is zero.
    int wait = (int)(2 * rtt);
    s->due = now + (wait < INTERVAL ? INTERVAL : wait > DEADLINE ? DEADLINE : wait);
    s->small_ok = 0;
    for (int j = 0; j < 2; j++) {
        unsigned len = j ? s->trial : SMALL_WIRE;
        size_write(b + SIZE_HEADER-2, len);
        tag(b + len-SIZE_TAG, i, b, len-SIZE_TAG);
        check_send(f, a, b, len);
    }
}
static int size_retry(WireSize *s) {
    if (!s->due || now < s->due) return 0;
    s->due = 0;
    if (!s->small_ok) {
        s->misses = 0;
        // A known peer may lose a single control packet while its link
        // is constrained. A legacy peer should not pay for rapid retries.
        s->next = now + (now < s->small_until ? NOTICE_MS : LEASE);
    // On a recently proven size, exhaust one proof window before
    // splitting data. Two missing replies are common on a lossy path.
    } else if (s->limited || ++s->misses >= (now < s->full_until ? DEADLINE/INTERVAL : 2)) {
        if (!s->limited) puts("UDP path: using two smaller outer datagrams");
        s->limited = 1;
        s->misses = 0;
        s->next = now + NOTICE_MS;
    } else return 1; // retry even if TCP is backing off
    return 0;
}
static int size_control(int i, int f, Addr *a, WireSize *s, uint8_t *b, size_t n) {
    if (n < SIZE_HEADER + SIZE_TAG) return 0;
    unsigned size = size_read(b + SIZE_HEADER-2);
    if (!memcmp(b, "XMS1", 4)) {
        if (size != n || n < SMALL_WIRE || n > MAX_PROBE) return 1;
        if (now >= s->answer_until) { s->answer_until = now + INTERVAL; s->replies = 0; }
        if (s->replies >= 2 || !valid_tag(b+n-SIZE_TAG, i, b, n-SIZE_TAG)) return 1;
        s->replies++;
        memcpy(b, "XMA1", 4);
        tag(b+SIZE_HEADER, i, b, SIZE_HEADER);
        check_send(f, a, b, SIZE_HEADER+SIZE_TAG);
        return 1;
    }
    if (memcmp(b, "XMA1", 4)) return 0;
    if (n != SIZE_HEADER+SIZE_TAG || now >= s->due ||
        memcmp(b+4, s->challenge, sizeof s->challenge) ||
        !valid_tag(b+SIZE_HEADER, i, b, SIZE_HEADER)) return 1;
    if (size == SMALL_WIRE) {
        s->small_ok = 1;
        s->small_until = now + LEASE;
    }
    if (size == s->trial) {
        if (size == s->largest) s->full_until = now + LEASE;
        if (s->limited) puts("UDP path: full datagram verified");
        s->due = s->limited = s->misses = 0;
        s->next = now + NOTICE_MS;
    }
    return 1;
}
static int send_halves(int i, int f, Addr *a, const uint8_t *data, unsigned size) {
    uint8_t b[SMALL_WIRE] = "XMF0";
    randombytes(b+4, 8);
    size_write(b + PART_HEADER-2, size);
    for (int part = 0; part < 2; part++) {
        b[3] = '0' + part;
        unsigned offset = part ? size/2 : 0;
        unsigned bytes = part ? size-offset : size/2;
        memcpy(b+PART_HEADER, data+offset, bytes);
        tag(b+PART_HEADER+bytes, i, b, PART_HEADER+bytes);
        if (!send_udp(f, a, b, PART_HEADER+bytes+SIZE_TAG)) return 0;
    }
    return 1;
}
static int receive_half(int i, int f, const uint8_t *b, size_t n) {
    if (n < PART_HEADER+SIZE_TAG || memcmp(b, "XMF", 3)) return 0;
    if (b[3] != '0' && b[3] != '1') return 1;
    unsigned size = size_read(b+PART_HEADER-2);
    if (size <= SMALL_WIRE || size > MAX_WIRE) return 1;
    unsigned offset = b[3] == '1' ? size/2 : 0;
    unsigned bytes = offset ? size-offset : size/2;
    if (n != PART_HEADER+bytes+SIZE_TAG || !valid_tag(b+n-SIZE_TAG, i, b, n-SIZE_TAG)) return 1;
    if (!halves[i][f] && !(halves[i][f] = calloc(WINDOW, sizeof(Half)))) return 1;
    Half *slots = halves[i][f], *p = slots;
    for (int j=0; j<WINDOW; j++) {
        Half *x = slots+j;
        if (now < x->until && !memcmp(x->id, b+4, sizeof x->id)) { p=x; break; }
        int busy = x->have != 3 && now < x->until;
        int keep = p->have != 3 && now < p->until;
        if (busy < keep || (busy == keep && x->until < p->until)) p=x;
    }
    if (now >= p->until || memcmp(p->id, b+4, sizeof p->id)) {
        memcpy(p->id, b+4, sizeof p->id);
        p->size = size;
        p->until = now + DEADLINE;
        p->have = 0;
    }
    unsigned bit = offset ? 2 : 1;
    if (p->size != size || (p->have & bit)) return 1;
    memcpy(p->data + offset, b+PART_HEADER, bytes);
    p->have |= bit;
    if (p->have == 3) host->receive(i, p->data, size);
    return 1;
}
