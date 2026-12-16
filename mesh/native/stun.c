#include "transport.h"

// Optional IPv4 Binding observations, isolated from authenticated route selection.
typedef struct {
    Addr server;
    uint8_t request[20];
    uint8_t mapping[6]; // XOR-MAPPED-ADDRESS, fixed IPv4 XOR mask
    int received;
} Observer;
static Observer observers[4];
static int count, attempt;
static int64_t next;

void stun_add(const char *spec) {
    char host[INET_ADDRSTRLEN];
    const char *sep = strchr(spec, ':');
    CHECK(sep && sep > spec && (size_t)(sep - spec) < sizeof host && sep[1] &&
              strspn(sep + 1, "0123456789") == strlen(sep + 1),
          "use an IPv4 STUN server and port");
    memcpy(host, spec, sep - spec);
    host[sep - spec] = 0;
    long portnum = strtol(sep + 1, NULL, 10);
    Addr a = {0};
    a.v4.sin_family = AF_INET;
    CHECK(portnum > 0 && portnum <= 65535 && inet_pton(AF_INET, host, &a.v4.sin_addr) == 1 &&
              valid_address(&a),
          "invalid STUN address");
    *port(&a) = htons(portnum);
    for (int i = 0; i < count; i++)
        if (equal(&a, &observers[i].server))
            return;
    CHECK(count < 4, "use at most four STUN observers");
    observers[count++].server = a;
}
static unsigned word(const uint8_t *b) { return (b[0] << 8) | b[1]; }
int stun_receive(Addr *a, const uint8_t *b, size_t n) {
    if (!attempt || n < 20 || word(b) != 0x101)
        return 0;
    for (int i = 0; i < count; i++) {
        Observer *o = observers + i;
        if (o->received || !equal(a, &o->server) || memcmp(b + 4, o->request + 4, 16))
            continue;
        if (word(b + 2) != n - 20 || n % 4)
            return 1;
        const uint8_t *result = NULL;
        for (size_t off = 20; off < n;) {
            unsigned kind = word(b + off), len = word(b + off + 2);
            off += 4;
            if (len > n - off)
                return 1;
            if (kind == 32) {
                if (result || len != 8 || word(b + off) != 1 || word(b + off + 2) == 0x2112)
                    return 1;
                result = b + off + 2;
            }
            off += (len + 3) & ~3u;
        }
        if (result) {
            memcpy(o->mapping, result, 6);
            o->received = 1;
        }
        return 1;
    }
    return 0;
}
static void report(void) {
    int hits = 0, unique = 0, state[2] = {0};
    const char *labels[] = {"unknown", "stable", "changed"};
    for (int i = 0; i < count; i++) {
        Observer *a = observers + i;
        if (!a->received)
            continue;
        hits++;
        int fresh = 1;
        for (int j = 0; j < i; j++) {
            Observer *b = observers + j;
            if (!b->received)
                continue;
            int different = memcmp(a->mapping, b->mapping, 6) != 0;
            if (!different)
                fresh = 0;
            int ip = same_ip(&a->server, &b->server);
            if (ip != (*port(&a->server) == *port(&b->server)) && state[ip] < 2)
                state[ip] = 1 + different;
        }
        unique += fresh;
    }
    printf("STUN %d responses, %d missing, %d distinct mappings, address %s, port %s\n", hits,
           count - hits, unique, labels[state[0]], labels[state[1]]);
}
void stun_tick(void) {
    if (!count || now < next)
        return;
    int sent = 0;
    for (int i = 0; i < count; i++) {
        Observer *o = observers + i;
        if (!attempt) {
            const uint8_t header[] = {0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42};
            memcpy(o->request, header, 8);
            randombytes(o->request + 8, 12);
            o->received = 0;
        }
        if (!o->received && attempt < 3) {
            send_udp(0, &o->server, o->request, 20);
            sent++;
        }
    }
    if (sent) {
        next = now + (500 << attempt);
        attempt++;
    } else {
        report();
        attempt = 0;
        next = now + 30000;
    }
}
