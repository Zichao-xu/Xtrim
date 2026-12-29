// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Lab-only E047 traffic check. No TUN, route, forwarding or firewall changes.
// A private, one-use test secret derives both disposable identities.
#include "mesh.h"
#include "paths.h"
#include <axis/device.h>
#include <poll.h>
#include <time.h>

static int fd, received, sent;
static size_t field_bytes;
static axis_device device;
static axis_dpeer *peer;
static axis_endpoint ep = {.len = 1, .b = {1}};

static uint64_t clock_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}
static void emit(void *ctx, const axis_out *o) {
    if (o->len && send(fd, o->msg, o->len, 0) == (ssize_t)o->len) field_bytes += o->len;
}
static void transmit(uint64_t now, int side) {
    axis_out out;
    axis_keypair *kp = axis_device_tx(&device, peer, now, &out);
    emit(NULL, &out);
    if (!kp) return;
    uint8_t msg[AXIS_HS_MAX_LEN] = {0};
    axis_buf packet = {msg, 1024, sizeof msg};
    memset(msg + AXIS_HDR_LEN, side + 1, packet.len);
    int ok = axis_seal_batch(kp, &packet, 1);
    axis_keypair_put(kp);
    if (ok && send(fd, msg, packet.len, 0) == (ssize_t)packet.len) {
        sent++;
        field_bytes += packet.len;
    }
}
static void receive_one(int side) {
    uint8_t msg[AXIS_HS_MAX_LEN + 1], st;
    ssize_t n = recv(fd, msg, sizeof msg, 0);
    if (n <= 0 || n > AXIS_HS_MAX_LEN) return;
    uint64_t now = clock_ns();
    axis_out out = {0};
    if (axis_msg_type(msg, n) != AXIS_MSG_DATA) {
        int rc;
        axis_device_control(&device, now, 0, msg, n, &ep, &out, &rc);
    } else {
        uint32_t idx;
        if (axis_peek_index(msg, n, &idx)) return;
        axis_dpeer *owner;
        axis_keypair *kp = axis_device_rx(&device, idx, now, &owner);
        if (!kp) return;
        axis_buf p = {msg, n, sizeof msg};
        if (owner == peer && axis_open_batch(kp, &p, 1, &st) == 1 && st == AXIS_OK) {
            uint8_t *payload = msg + AXIS_HDR_LEN;
            int frame = axis_is_frame(payload, p.len);
            axis_device_rx_ok(&device, peer, kp, &ep, now, p.len && !frame);
            if (frame) axis_device_frame(&device, peer, kp, payload, p.len, &ep, now, &out);
            else if (p.len == 1024) {
                for (size_t i = 0; i < p.len; i++) CHECK(payload[i] == 2 - side, "wrong payload");
                received++;
            }
        }
        axis_keypair_put(kp);
    }
    emit(NULL, &out);
}
static uint64_t exchange(int side, uint8_t secret[32], uint64_t limit, int quick) {
    sent = received = 0;
    field_bytes = 0;
    uint8_t seeds[2][32], pair[32], pub[32];
    static const uint8_t label[] = "AXIS disposable field pair";
    axis_kdf(seeds[0], seeds[1], pair, secret, label, sizeof label - 1);
    axis_node_id(pub, seeds[1-side]);
    CHECK(!axis_device_init(&device, seeds[side], 1), "device init");
    peer = axis_device_add_peer(&device, pub, pair, &ep);
    CHECK(peer, "pair init");
    axis_wipe(secret, 32);
    axis_wipe(seeds, sizeof seeds);
    axis_wipe(pair, sizeof pair);
    uint64_t start = clock_ns(), next = start, first = 0;
    struct pollfd p = {fd, POLLIN, 0};
    for (;;) {
        uint64_t now = clock_ns();
        if (now - start >= limit || (quick && received && sent)) break;
        if (now >= next && (!quick || !side || peer->cur)) {
            axis_device_tick(&device, now, emit, NULL);
            transmit(now, side);
            next = now + (quick ? 1000000 : 100000000);
        }
        if (poll(&p, 1, quick ? 1 : 50) > 0) receive_one(side);
        if (received && !first) first = clock_ns() - start;
    }
    return first;
}

#ifndef AXIS_ALLOCATION_LAB
// Exercise the production Binding provider on the same connected UDP
// socket as E047. Only the configured test peer can receive a response.
static void observe(struct sockaddr_in remote, const char *ip, const char *service) {
    char spec[32];
    snprintf(spec, sizeof spec, "%s:%s", ip, service);
    stun_add(spec);
    udp[0] = fd;
    Addr peer_addr = {.v4 = remote};
    struct pollfd poller = {fd, POLLIN, 0};
    uint64_t start = clock_ns();
    while (clock_ns() - start < 4000000000ULL) {
        now = clock_ns() / 1000000;
        stun_tick();
        if (poll(&poller, 1, 50) <= 0) continue;
        uint8_t buf[64];
        ssize_t n = recv(fd, buf, sizeof buf, 0);
        if (n <= 0 || stun_receive(&peer_addr, buf, n)) continue;
        if (n != 20 || memcmp(buf, (uint8_t[]){0,1,0,0,0x21,0x12,0xa4,0x42}, 8)) continue;
        buf[0] = 1;
        buf[3] = 12;
        memcpy(buf + 20, (uint8_t[]){0,32,0,8,0,1}, 6);
        memcpy(buf + 26, &remote.sin_port, 2);
        memcpy(buf + 28, &remote.sin_addr, 4);
        for (int i = 0; i < 6; i++) buf[26+i] ^= buf[4 + (i < 2 ? i : i-2)];
        send(fd, buf, 32, 0);
    }
}
static struct sockaddr_in endpoint(char *ip, char *service) {
    char *end;
    long port = strtol(service, &end, 10);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
    CHECK(!*end && port >= 1024 && port <= 65535 && inet_pton(AF_INET, ip, &a.sin_addr) == 1,
          "expected IPv4 and unprivileged port");
    return a;
}
int main(int argc, char **argv) {
    CHECK(argc == 6 && (!strcmp(argv[1],"0") || !strcmp(argv[1],"1")),
          "field-pair SIDE LOCAL_IP LOCAL_PORT PEER_IP PEER_PORT");
    int side = atoi(argv[1]);
    uint8_t secret[32];
    read_exact("secret", secret, sizeof secret, 1);
    struct sockaddr_in local = endpoint(argv[2], argv[3]), remote = endpoint(argv[4], argv[5]);
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(fd >= 0 && !bind(fd, (void *)&local, sizeof local) &&
          !connect(fd, (void *)&remote, sizeof remote), "socket setup");
    observe(remote, argv[4], argv[5]);
    uint64_t first = exchange(side, secret, 10000000000ULL, 0);
    printf("sent=%d verified=%d bytes_out=%zu first_ms=%llu handshakes=%llu\n",
           sent, received, field_bytes, (unsigned long long)(first / 1000000),
           (unsigned long long)peer->handshakes);
    axis_device_free(&device);
    close(fd);
    return !sent || !received;
}
#endif
