// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "record.h"

// One private, replaceable hint per peer and address family. No keys, host names,
// roster indexes, interface numbers, timestamps or path proofs are persisted.
static const char cache_path[] = "last-paths";
typedef struct {
    uint8_t id[32], v4[6], v6[18]; // network-order port, then address; absent if port is zero
} LastPath;
static struct {
    struct {
        uint8_t checksum[32];
        LastPath paths[SLOTS];
    } file;
    int count, dirty;
    int64_t next;
} path_cache;

// pair_roster binds the discovery secret to both admissions. An identical
// member name, address or node key after a rejoin cannot recover the old hint.
static void cache_id(uint8_t id[32], int i) {
    uint8_t ids[3][32];
    memcpy(ids[0], digest, 32);
    memcpy(ids[1], members[local_id].key, 32);
    memcpy(ids[2], members[i].key, 32);
    static const char label[] = "Xtrim local path cache";
    axis_hmac(id, members[i].secret, 32, label, sizeof label - 1, ids, sizeof ids);
}

static int cache_find(const uint8_t id[32], int start) {
    while (start < path_cache.count && memcmp(id, path_cache.file.paths[start].id, 32)) start++;
    return start;
}

static void cache_verified(int i, int f, const Addr *endpoint) {
    Addr a = *endpoint;
    if (i == local_id || a.sa.sa_family != family(f) || !*port(&a) || !valid_address(&a)) return;
    uint8_t id[32];
    cache_id(id, i);
    int j = cache_find(id, 0);
    if (j == SLOTS) return;
    LastPath *p = &path_cache.file.paths[j];
    if (j == path_cache.count) {
        *p = (LastPath){0};
        memcpy(p->id, id, sizeof id);
        path_cache.count++;
    }
    uint8_t *to = f ? p->v6 : p->v4;
    size_t n = f ? 16 : 4;
    if (!memcmp(to, port(&a), 2) && !memcmp(to + 2, ipbytes(&a), n)) return;
    memcpy(to, port(&a), 2);
    memcpy(to + 2, ipbytes(&a), n);
    path_cache.dirty = 1;
}

// Compact in current member order. Roster edits already preserve live Connect
// paths; only a fresh open supplies the saved tuples for revalidation.
static void cache_members(int count, int restore) {
    int keep = 0;
    LastPath *paths = path_cache.file.paths;
    for (int i = 0; i < count; i++) {
        if (i == local_id) continue;
        uint8_t id[32];
        cache_id(id, i);
        int j = cache_find(id, keep);
        if (j == path_cache.count) continue;
        LastPath saved = paths[j];
        paths[j] = paths[keep];
        paths[keep++] = saved;
        if (!restore) continue;
        for (int f = 0; f < FAMILIES; f++) {
            const uint8_t *from = f ? saved.v6 : saved.v4;
            Addr a = {0};
            a.sa.sa_family = family(f);
            memcpy(port(&a), from, 2);
            memcpy(ipbytes(&a), from + 2, f ? 16 : 4);
            if (*port(&a) && valid_address(&a)) connect_remember(i, f, &a);
        }
    }
    if (keep != path_cache.count) {
        path_cache.count = keep;
        path_cache.dirty = 1;
    }
}

static void cache_open(int count) {
    memset(&path_cache, 0, sizeof path_cache);
    int fd = record_input(cache_path, 1, 0);
    if (fd < 0) return;
    uint8_t sum[32], extra;
    ssize_t n = read(fd, &path_cache.file, sizeof path_cache.file);
    int complete = n > (ssize_t)sizeof sum && read(fd, &extra, 1) == 0;
    close(fd);
    if (!complete || (n - sizeof sum) % sizeof(LastPath)) return;
    axis_sha3(sum, (const uint8_t *)path_cache.file.paths, n - sizeof sum);
    if (memcmp(sum, path_cache.file.checksum, sizeof sum)) return;
    path_cache.count = (n - sizeof sum) / sizeof(LastPath);
    cache_members(count, 1);
}

// Coalesce changes at the existing member-notice cadence. A cache miss or
// unwritable home must never break the tunnel or trigger a tight I/O retry.
static void cache_flush(int closing) {
    if (!path_cache.dirty || (!closing && now < path_cache.next)) return;
    path_cache.dirty = 0;
    path_cache.next = now + NOTICE_MS;
    if (!path_cache.count) {
        unlink(cache_path);
        return;
    }
    size_t bytes = path_cache.count * sizeof(LastPath);
    axis_sha3(path_cache.file.checksum, (const uint8_t *)path_cache.file.paths, bytes);
    record_write(cache_path, &path_cache.file, sizeof path_cache.file.checksum + bytes, 0);
}
