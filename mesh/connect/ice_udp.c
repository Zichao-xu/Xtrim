// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// The pinned library exposes no public pre-send socket callback. Its UDP
// factory creates and binds the socket synchronously, before the caller
// can use it. Keep the source intact and wrap only this factory.
#define udp_create_socket juice_bound_socket
#include "udp.c"
#undef udp_create_socket

extern int ice_protect_socket(uintptr_t fd, int family);
socket_t udp_create_socket(const udp_socket_config_t *config) {
    socket_t fd = juice_bound_socket(config);
    if (fd == INVALID_SOCKET) return fd;
#ifdef _WIN32
    // libjuice's poll interrupt is a local wakeup, never a data socket.
    if (config->bind_address && !strcmp(config->bind_address,"localhost")) return fd;
#endif
    if (ice_protect_socket((uintptr_t)fd,udp_get_family(fd))) return fd;
    closesocket(fd);
    return INVALID_SOCKET;
}
