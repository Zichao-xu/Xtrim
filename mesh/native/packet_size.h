// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// IPv6, UDP, sealed AXIS record, XL2 marker and confirmation, outer tag
// and the largest E061 header. The native build checks these against the
// encoder. Keep accepting previous clients' larger ordinary IP packets.
enum {
    MESH_WIRE = 1500 - 40 - 8,
    MESH_IP_MAX = MESH_WIRE - 32,
    MESH_MTU = MESH_IP_MAX - (4 + 4) - 32 - 16
};
