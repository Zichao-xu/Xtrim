// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// This test runs only in a fresh temporary private home (path-cache.sh).
#undef NDEBUG
#include <assert.h>
#include "transport.h"
#include "path_cache.h"

static uint8_t network_id[32];
const uint8_t *digest = network_id;
Peer members[SLOTS];
int local_id;
int64_t now;
static Addr restored[SLOTS][FAMILIES];
static int offered;

_Noreturn void net_fail(const char *why) {
    fprintf(stderr, "%s\n", why);
    abort();
}

void connect_remember(int i, int f, const Addr *endpoint) {
    assert(i != local_id && !restored[i][f].sa.sa_family);
    restored[i][f] = *endpoint;
    offered++;
}

static void reopen(int n, int expected) {
    memset(restored, 0, sizeof restored);
    offered = 0;
    cache_open(n);
    assert(offered == expected);
}

static Addr address(int f, const char *ip, int number) {
    Addr a = {0};
    a.sa.sa_family = family(f);
    assert(inet_pton(family(f), ip, ipbytes(&a)) == 1);
    *port(&a) = htons(number);
    return a;
}

int main(void) {
    Addr first = address(0, "192.0.2.3", 40000), second = address(0, "192.0.2.4", 40001);
    Addr v6 = address(1, "2001:db8::3", 41000);
    for (int i = 0; i < 3; i++) {
        memset(members[i].key, 10 + i, 32);
        memset(members[i].secret, 20 + i, 32);
    }
    reopen(3, 0);
    cache_verified(1, 0, &first);
    cache_verified(1, 1, &v6);
    cache_verified(2, 0, &second);
    cache_flush(0);
    struct stat st;
    assert(!stat(cache_path, &st) && !(st.st_mode & 077));
    uint8_t disk[sizeof path_cache.file];
    int fd = record_input(cache_path, 1, 0);
    assert(fd >= 0 && read(fd, disk, sizeof disk) == st.st_size);
    close(fd);
    for (int i = 0; i < 3; i++)
        for (off_t j = 0; j + 32 <= st.st_size; j++)
            assert(memcmp(disk + j, members[i].key, 32) && memcmp(disk + j, members[i].secret, 32));

    // One burst, one write. Shutdown flushes the last port even before the next notice.
    *port(&first) = htons(40005);
    cache_verified(1, 0, &first);
    cache_flush(0);
    assert(path_cache.dirty);
    cache_flush(1);
    reopen(3, 3);
    assert(equal(&restored[1][0], &first) && equal(&restored[1][1], &v6));
    assert(equal(&restored[2][0], &second));
    cache_verified(1, 0, &first);
    assert(!path_cache.dirty);
    Peer old = members[1];
    members[1] = members[2];
    members[2] = old;
    reopen(3, 3);
    assert(equal(&restored[2][0], &first) && equal(&restored[1][0], &second));

    // Same keys in another network, or fresh admissions of the same devices.
    network_id[0]++;
    reopen(3, 0);
    network_id[0]--;
    members[2].secret[0]++;
    reopen(3, 1);
    assert(equal(&restored[1][0], &second));
    members[2].secret[0]--;
    reopen(3, 3);
    cache_members(2, 0);
    assert(offered == 3 && path_cache.dirty); // a live update does not re-offer
    now += NOTICE_MS;
    cache_flush(0);
    reopen(3, 1);
    assert(equal(&restored[1][0], &second));

    assert(!chmod(cache_path, 0644));
    reopen(3, 0);
    assert(!chmod(cache_path, 0600));
    assert(!rename(cache_path, "saved") && !symlink("saved", cache_path));
    reopen(3, 0);
    assert(!unlink(cache_path) && !rename("saved", cache_path));
    fd = open(cache_path, O_RDWR);
    assert(fd >= 0 && pread(fd, disk, 1, 32) == 1);
    disk[0] ^= 1;
    assert(pwrite(fd, disk, 1, 32) == 1);
    close(fd);
    reopen(3, 0);
    assert(!truncate(cache_path, 10));
    reopen(3, 0);
    assert(!truncate(cache_path, sizeof path_cache.file + 1));
    reopen(3, 0);
    assert(!unlink(cache_path) && !mkdir(cache_path, 0700));
    reopen(3, 0);
    cache_verified(1, 0, &second);
    cache_flush(1);
    assert(!rmdir(cache_path));
    puts("Private path hints: recovery, roster changes, write batching and file failures passed");
}
