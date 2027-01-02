// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// Exercise Connect's on-demand UDP sizing with no external packets.
#undef NDEBUG
#include <assert.h>
#include "paths.h"

enum { INTERVAL = RETRY_MS, DEADLINE = PATH_CHECK_MS, LEASE = PATH_LEASE_MS };
int64_t now = 1;
static int sent, delivered;
static uint8_t original[2048], frames[4][2048];
static size_t lengths[4];
static void receive(int i, const uint8_t *p, size_t n) {
    assert(i == 1 && n <= sizeof original && !memcmp(p, original, n));
    delivered++;
}
static const ConnectHost receiver = {.receive = receive};
const ConnectHost *host = &receiver;
_Noreturn void net_fail(const char *why) { fprintf(stderr, "%s\n", why); abort(); }
void tag(uint8_t out[32], int i, const uint8_t *b, size_t n) {
    uint8_t key[32] = {0};
    key[0] = i;
    axis_hmac(out, key, sizeof key, b, n, NULL, 0);
}
int valid_tag(const uint8_t *mac, int i, const uint8_t *b, size_t n) {
    uint8_t expected[32];
    tag(expected, i, b, n);
    return !memcmp(expected, mac, sizeof expected);
}
int send_udp(int f, Addr *a, const void *b, size_t n) {
    assert(!f && a && sent < 4 && n <= sizeof frames[0]);
    memcpy(frames[sent], b, n);
    lengths[sent++] = n;
    return 1;
}
static void check_send(int f, Addr *a, const void *b, size_t n) { assert(send_udp(f,a,b,n)); }
#include "path_size.h"

int main(void) {
    Addr a = {0};
    WireSize quality = {0};
    size_loss(&quality);
    size_loss(&quality); // the same clock tick is still one observation
    assert(!quality.impaired);
    now += INTERVAL;
    size_loss(&quality);
    assert(quality.impaired == now + LEASE);
    now += LEASE;
    assert(now >= quality.impaired);
    quality.route = 1;
    size_clear(1,0,&quality);
    assert(!quality.route && !quality.missed && !quality.impaired);
    WireSize tx = {0}, rx = {0};
    // Exercise the real tag implementation across the control/data boundary.
    for (size_t n=MAX_PROBE; n<=MAX_WIRE; n++) {
        WireSize probe = {0}, peer = {0};
        sent = 0;
        size_test(1,0,&a,&probe,n,10);
        assert(sent == 2 && lengths[0] == SMALL_WIRE && lengths[1] == MAX_PROBE);
        assert(size_control(1,0,&a,&peer,frames[1],lengths[1]) && sent == 3);
        assert(size_control(1,0,&a,&probe,frames[2],lengths[2]) && !probe.due);
    }
    sent = 0;
    size_test(1,0,&a,&tx,0,10);
    size_test(1,0,&a,&tx,MAX_WIRE+1,10);
    assert(!sent && !tx.due);
    memcpy(frames[0],"XMS1",4);
    size_write(frames[0]+SIZE_HEADER-2,MAX_WIRE);
    assert(size_control(1,0,&a,&rx,frames[0],MAX_WIRE) && !sent && !rx.replies);
    size_test(1,0,&a,&tx,1452,10);
    now += DEADLINE;
    assert(!size_retry(&tx) && !tx.limited); // no size support
    now += LEASE;
    for (int j=0; j<2; j++) {
        sent = 0;
        size_test(1,0,&a,&tx,1452,10);
        assert(sent == 2 && lengths[0] == SMALL_WIRE && lengths[1] == 1452);
        assert(size_control(1,0,&a,&rx,frames[0],lengths[0]));
        assert(size_control(1,0,&a,&tx,frames[2],lengths[2]));
        now += INTERVAL;
        assert(size_retry(&tx) == (j==0));
        assert(tx.limited == (j==1));
    }
    randombytes(original,sizeof original);
    for (int j=0; j<WINDOW; j++) {
        sent = 0;
        assert(send_halves(1,0,&a,original,1451));
        assert(lengths[0] <= SMALL_WIRE && lengths[1] <= SMALL_WIRE);
        receive_half(1,0,frames[1],lengths[1]);
        receive_half(1,0,frames[1],lengths[1]);
        assert(delivered == j);
        receive_half(1,0,frames[0],lengths[0]);
        assert(delivered == j+1);
    }
    // Same clock tick, every slot completed. Interleave two new records.
    sent = 0;
    assert(send_halves(1,0,&a,original,1452));
    assert(send_halves(1,0,&a,original,2048));
    int order[] = {0,2,1,3};
    for (int j=0; j<4; j++) receive_half(1,0,frames[order[j]],lengths[order[j]]);
    assert(delivered == WINDOW+2);
    sent = 0;
    assert(send_halves(1,0,&a,original,1452));
    receive_half(1,0,frames[0],lengths[0]);
    frames[1][PART_HEADER] ^= 1;
    receive_half(1,0,frames[1],lengths[1]);
    frames[1][PART_HEADER] ^= 1;
    now += DEADLINE;
    receive_half(1,0,frames[1],lengths[1]);
    assert(delivered == WINDOW+2);
    now += NOTICE_MS;
    sent = 0;
    size_test(1,0,&a,&tx,1452,10);
    assert(size_control(1,0,&a,&rx,frames[1],lengths[1]));
    assert(size_control(1,0,&a,&tx,frames[2],lengths[2]));
    assert(!tx.limited && !tx.due);
    // Once the full size has actually passed on this route, two lost
    // replies are insufficient. A persistent size change still works.
    now += NOTICE_MS;
    for (int j=1;j<=DEADLINE/INTERVAL;j++) {
        sent=0;
        size_test(1,0,&a,&tx,1452,10);
        assert(sent==2 && size_control(1,0,&a,&rx,frames[0],lengths[0]));
        assert(size_control(1,0,&a,&tx,frames[2],lengths[2]));
        now+=INTERVAL;
        assert(size_retry(&tx)==(j<DEADLINE/INTERVAL));
        assert(tx.limited==(j==DEADLINE/INTERVAL));
    }
    size_clear(1,0,&tx);
    assert(!halves[1][0]);
    puts("UDP sizing, legacy peer, interleaved records, duplicate, integrity, expiry and restoration passed");
}
