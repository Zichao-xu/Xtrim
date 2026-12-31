// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// DNS, DNS over TLS and DNS over QUIC. HTTPS cannot be classified by port.
static const uint16_t resolver_ports[] = {53, 853};

// The mobile hosts deliver IPv4 packets here before encryption. An explicit
// selection stays pinned even after withdrawal (resolver == 0). Only the
// first fragment has ports; without it later fragments cannot be reassembled.
static inline int alternate_dns(const uint8_t *ip, size_t n, uint32_t resolver) {
    if (n < 20 || (ip[0] >> 4) != 4 || (ip[9] != 6 && ip[9] != 17)) return 0;
    size_t header = (ip[0] & 15) * 4;
    if (header < 20 || n < header + 4 || (ip[6] & 31) || ip[7]) return 0;
    unsigned port = ip[header+2]*256 + ip[header+3];
    for (size_t i=0; i<sizeof resolver_ports/sizeof *resolver_ports; i++)
        if (port == resolver_ports[i]) return !resolver || memcmp(ip+16,&resolver,4) != 0;
    return 0;
}
