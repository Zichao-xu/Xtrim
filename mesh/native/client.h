// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Public entry points for the installed client. No command or platform
// service code is needed when embedding Mesh in a packet provider.
#ifndef AXIS_PACKET_FLOW
int mesh_main(int argc, char **argv);
#ifdef __APPLE__
typedef struct {
    int fd;
    int (*prepare_kernel)(void);
    int (*ready)(int, const char *);
} MeshHost;
// A null host only saves the signed choice. A live host lasts until exit.
int mesh_control(char *program, const MeshHost *host, const char *network, const char *choice);
#endif
#endif
