// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "exit_check.h"

// A network can block public STUN while ordinary traffic works. During
// the second round try the already resolved TCP services over the exit.
// Complete only the TCP handshake, without sending any application data.
typedef struct {
    struct pollfd sockets[2];
    int count;
} ExitTCP;

static inline void end_tcp_check(ExitTCP *tcp) {
    for (int i = 0; i < tcp->count; i++) socket_close(tcp->sockets[i].fd);
    tcp->count = 0;
}

static inline void check_desktop_exit(ExitCheck *c, ExitTCP *tcp, int64_t t,
                                      int64_t heard, const char *device,
                                      int (*send_check)(Addr *, const uint8_t *, size_t)) {
    int previous = c->round;
    if (previous == 1 && t >= c->next && heard && t - heard < PATH_LEASE_MS) {
        Addr services[2];
        int n = exit_brokers(services, 2);
        for (int i = 0; i < n; i++) {
            int fd = tunnel_socket(device, SOCK_STREAM);
            if (fd < 0) continue;
            if (!connect(fd, &services[i].sa, addrsize(0))) {
                socket_close(fd);
                exit_success(c, t);
                break;
            }
            if (socket_connecting()) tcp->sockets[tcp->count++] = (struct pollfd){fd, POLLOUT, 0};
            else socket_close(fd);
        }
    }
    if (c->round && tcp->count && heard && t - heard < PATH_LEASE_MS) {
        int ready = poll(tcp->sockets, tcp->count, 0);
        if (ready < 0) end_tcp_check(tcp);
        for (int i = tcp->count - 1; i >= 0 && ready > 0; i--) {
            struct pollfd *p = tcp->sockets + i;
            if (!p->revents) continue;
            int error;
            socklen_t len = sizeof error;
            if ((p->revents & POLLOUT) && !getsockopt(p->fd, SOL_SOCKET, SO_ERROR, (void *)&error, &len) && !error) {
                exit_success(c, t);
                break;
            }
            // A refusal or local policy failure does not prove an outage.
            socket_close(p->fd);
            *p = tcp->sockets[--tcp->count];
        }
    }
    exit_check(c, t, heard, send_check);
    if (!c->round) {
        if (previous == 2 && c->state == INTERNET_OFFLINE && tcp->count != 2)
            c->state = INTERNET_UNKNOWN;
        end_tcp_check(tcp);
    }
}
