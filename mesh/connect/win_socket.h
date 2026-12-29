// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#pragma once
#include "win_net.h"
#define MSG_DONTWAIT 0
#define socket_close closesocket
static inline int socket_again(void) {
    int err = WSAGetLastError();
    return err == WSAEWOULDBLOCK || err == WSAEINTR || err == WSAEINPROGRESS;
}
static inline int poll(struct pollfd *p, int n, int delay) {
    WSAPOLLFD active[n];
    int count = 0;
    for (int i = 0; i < n; i++) {
        p[i].revents = 0;
        if (p[i].fd != INVALID_SOCKET) active[count++] = p[i];
    }
    if (!count) { Sleep(delay); return 0; }
    int r = WSAPoll(active, count, delay);
    if (r < 0) errno = WSAGetLastError() == WSAEINTR ? EINTR : EIO;
    for (int i = 0, j = 0; i < n; i++)
        if (p[i].fd != INVALID_SOCKET) p[i].revents = active[j++].revents;
    return r;
}
// Windows socket handles have 32 significant bits. A connected loopback
// datagram pair carries only process-local ICE and gateway worker events.
static inline int channel_pair(int fd[2], int blocking_worker) {
    struct sockaddr_in a[2] = {0};
    fd[0] = fd[1] = -1;
    for (int i = 0; i < 2; i++) {
        a[i].sin_family = AF_INET;
        a[i].sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int len = sizeof a[i];
        fd[i] = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd[i] < 0 || bind(fd[i], (struct sockaddr *)&a[i], len) ||
            getsockname(fd[i], (struct sockaddr *)&a[i], &len)) goto fail;
    }
    for (int i = 0; i < 2; i++) {
        u_long one = 1;
        if (connect(fd[i], (struct sockaddr *)&a[1-i], sizeof a[i]) ||
            ((!i || !blocking_worker) && ioctlsocket(fd[i], FIONBIO, &one))) goto fail;
    }
    return 0;
fail:
    for (int i = 0; i < 2; i++) if (fd[i] >= 0) closesocket(fd[i]);
    return -1;
}
