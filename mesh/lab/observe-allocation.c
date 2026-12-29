// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Lab-only sender. A run uses one approved receiver with four test sockets.
// No listening, replies or traffic to predicted addresses.
#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv) {
    struct sockaddr_in dst = {.sin_family = AF_INET};
    if (argc != 4 || inet_pton(AF_INET, argv[1], &dst.sin_addr) != 1) return 1;
    char *end;
    long base = strtol(argv[2], &end, 10);
    if (*end || base < 49152 || base > 65532) return 1;
    uint32_t marker = htonl(strtoul(argv[3], &end, 16));
    if (*end || !marker) return 1;
    for (int trial = 0; trial < 8; trial++) {
        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) return 1;
        for (int i = 0; i < 4; i++) {
            dst.sin_port = htons(base + i);
            if (sendto(fd, &marker, sizeof marker, 0, (void *)&dst, sizeof dst) != sizeof marker)
                return 1;
            usleep(100000);
        }
        close(fd);
    }
    puts("8 groups of four observations sent");
}
