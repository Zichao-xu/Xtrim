// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "record.h"
// The last real addresses of the discovery services, in the private home of every platform. Names
// are stored as digests. Losing the file only costs a lookup.
static const char service_path[] = "last-services";
typedef struct { uint8_t checksum[32]; ServiceAddress list[SERVICE_NAMES]; } ServiceFile;
static inline void services_open(void) {
    ServiceFile f;
    uint8_t sum[32], extra;
    int fd = record_input(service_path, 1, 0);
    if (fd < 0) return;
    ssize_t n = read(fd, &f, sizeof f);
    int complete = n > (ssize_t)sizeof sum && read(fd, &extra, 1) == 0;
    close(fd);
    if (!complete || (n - sizeof sum) % sizeof *f.list) return;
    axis_sha3(sum, (const uint8_t *)f.list, n - sizeof sum);
    if (!memcmp(sum, f.checksum, sizeof sum)) discovery_import(f.list, (n - sizeof sum) / sizeof *f.list);
}
static inline void services_flush(void) {
    ServiceFile f = {0};
    int n = discovery_export(f.list);
    if (!n) return;
    axis_sha3(f.checksum, (const uint8_t *)f.list, n * sizeof *f.list);
    record_write(service_path, &f, sizeof f.checksum + n * sizeof *f.list, 0);
}
