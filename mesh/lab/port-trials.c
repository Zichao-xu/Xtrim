// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Loopback only. Every label, including every miss, maps to a UDP socket
// owned by this process. No destination address or port is accepted as input.
#define AXIS_ALLOCATION_LAB
#include "field-pair.c"
#include <sys/wait.h>
#include "../connect/paths.c"

enum { BUDGET = 8, SPACE = 65536 - 1024 };
typedef struct {
    int label, sock;
    struct sockaddr_in addr;
} Binding;
static Binding pool[2 * BUDGET + 1];
static int used;

static Binding *bind_label(int label) {
    for (int i = 0; i < used; i++) if (pool[i].label == label) return pool + i;
    CHECK(used < 2 * BUDGET + 1, "budget exceeded");
    Binding *b = pool + used++;
    b->label = label;
    b->sock = socket(AF_INET, SOCK_DGRAM, 0);
    b->addr = (struct sockaddr_in){.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof b->addr;
    CHECK(b->sock >= 0 && !bind(b->sock, (void *)&b->addr, len) &&
          !getsockname(b->sock, (void *)&b->addr, &len), "bind lab socket");
    return b;
}
static int traffic(Binding *a, Binding *b) {
    uint8_t secret[32];
    randombytes(secret, sizeof secret);
    pid_t child = fork();
    CHECK(child >= 0, "cannot fork isolated peer");
    int side = child == 0;
    fd = (side ? b : a)->sock;
    struct sockaddr_in *to = &(side ? a : b)->addr;
    CHECK(!connect(fd, (void *)to, sizeof *to), "cannot connect lab pair");
    uint64_t first = exchange(side, secret, 1000000000, 1);
    int ok = first && sent && received;
    axis_device_free(&device);
    if (side) _exit(!ok);
    int status;
    CHECK(waitpid(child, &status, 0) == child, "cannot reap peer");
    return ok && WIFEXITED(status) && !WEXITSTATUS(status);
}
// Run the native first coordinated check, including its real authenticated
// reply. The fixture drops unmatched packets in both directions.
static int attempt(const int *guess, int count, const int *actual, int sources) {
    Binding *a = bind_label(-1), *hit = NULL;
    Path paths[BUDGET] = {0};
    packets = bytes = 0;
    now = clock_ns() / 1000000;
    udp[0] = a->sock;
    for (int i = 0; i < count; i++) {
        paths[i].endpoint.v4 = bind_label(guess[i])->addr;
        probe(1, 0, paths + i);
    }
    for (int i = 0; i < sources; i++) {
        Binding *src = bind_label(actual[i]);
        udp[0] = src->sock;
        Path back = {.endpoint.v4 = a->addr};
        probe(0, 0, &back);
        uint8_t req[37], rev[37], response[69];
        CHECK(recv(a->sock, rev, sizeof rev, MSG_DONTWAIT) == 36, "reverse check");
        if (recv(src->sock, req, sizeof req, MSG_DONTWAIT) != 36) continue;
        int j = 0;
        while (j < count && guess[j] != actual[i]) j++;
        CHECK(j < count && !memcmp(req,"AXP3",4) && !memcmp(rev,"AXP3",4), "wrong check");
        Path *out = paths + j;
        answer(0, 0, &back, req + 4);
        udp[0] = a->sock;
        answer(1, 0, out, rev + 4);
        self = 0;
        CHECK(recv(a->sock, response, sizeof response, MSG_DONTWAIT) == 68, "reply");
        reply(1, 0, out, &out->endpoint, response, 0);
        self = 1;
        CHECK(recv(src->sock, response, sizeof response, MSG_DONTWAIT) == 68, "reverse reply");
        reply(0, 0, &back, &back.endpoint, response, 0);
        CHECK(out->deadline > now && back.deadline > now, "unverified pair");
        hit = src;
    }
    int ok = hit && traffic(a, hit);
    while (used) close(pool[--used].sock);
    return ok;
}
static void draw(int *v, int start) {
    for (int i = start; i < BUDGET; i++) {
        uint32_t x;
        randombytes(&x, sizeof x);
        v[i] = x % SPACE;
        for (int j = 0; j < i; j++) if (v[i] == v[j]) { i--; break; }
    }
}
int main(void) {
    static ConnectHost lab;
    static Peer pair[2];
    randombytes(lab.context, sizeof lab.context);
    host = &lab;
    peers = pair;
    npeers = 2;
    randombytes(pair[0].secret, 32);
    memcpy(pair[1].secret, pair[0].secret, 32);
    for (int i = 0; i < 2; i++) {
        randombytes(pair[i].key, 32);
        links[i].paths[0].deadline = links[i].paths[0].expires = INT64_MAX;
    }
    int a,b,c,d;
    while (scanf("%d %d %d %d", &a,&b,&c,&d) == 4) {
        CHECK(a>=0 && a<SPACE && b>=0 && b<SPACE && c>=0 && c<SPACE && d>=0 && d<SPACE, "label");
        int step = (c-b+SPACE)%SPACE, window[BUDGET], left[BUDGET], right[BUDGET];
        int prediction = (b-a+SPACE)%SPACE == step ? (c+step)%SPACE : c;
        for (int j = 0; j < BUDGET; j++) window[j] = (c+j)%SPACE;
        draw(left, 0);
        right[0] = d;
        draw(right, 1);
        int *targets[] = {&c, &prediction, window, left};
        for (int k = 0; k < 4; k++) {
            int ok = attempt(targets[k], k < 2 ? 1 : BUDGET, k == 3 ? right : &d,
                             k == 3 ? BUDGET : 1);
            printf("%d %llu %llu%c", ok, (unsigned long long)packets, (unsigned long long)bytes, k == 3 ? '\n' : ' ');
        }
    }
}
