// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// No network / Xtrim command. Creates only its own new private test directory.
#include <limits.h>
#include "mesh.h"
#ifdef _WIN32
#include "win_files.h"
#endif
#include "live_status.h"

_Noreturn void net_fail(const char *why) {
    fprintf(stderr, "FAIL: %s (errno=%d", why, errno);
#ifdef _WIN32
    fprintf(stderr, ", Win32=%lu", (unsigned long)GetLastError());
#endif
    fputs(")\n", stderr);
    exit(1);
}

int main(void) {
    const char *dir = "xt46-live-fixture";
#ifdef _WIN32
    CHECK(!win_private_dir(dir, 0), "cannot create private home, run elevated in a fresh directory");
#else
    CHECK(!mkdir(dir, 0700), "create private home");
#endif
    CHECK(!chdir(dir), "enter private home");
    static Policy policy = {.version="7", .count=4};
    uint8_t id[32] = {9};
    LiveStatus s = {.network={9}, .revision="7", .local_network=1,
                    .path={0, PATH_DIRECT, PATH_RELAY, PATH_RECOVERING}}, got;
    CHECK(!read_live(&got,id,&policy), "missing view");
    int fd = open_live();
    CHECK(fd >= 0, "obtain publisher lifetime lock");
    CHECK(!read_live(&got,id,&policy), "empty record must not be live");
    strcpy(s.hosts[1],"lab-gateway.local");
    CHECK(valid_host((const uint8_t *)s.hosts[1],strlen(s.hosts[1])) &&
          !valid_host((const uint8_t *)"bad\"name",8) &&
          !valid_host((const uint8_t *)s.hosts[1],sizeof s.hosts[1]),"hostname validation");
    CHECK(write_live(fd,&s), "initial publish");
    CHECK(read_live(&got,id,&policy) && !memcmp(&got,&s,sizeof s), "fresh locked read");
    CHECK(!strcmp(connection_label(got.path[1],1,0),"Connected (direct)") &&
          !strcmp(connection_label(got.path[2],1,0),"Connected (relay)") &&
          !strcmp(connection_label(got.path[1],1,1),"connected") &&
          !strcmp(connection_label(got.path[2],1,1),"connected") &&
          !strcmp(connection_label(got.path[3],1,1),"searching"), "connection labels");
    puts("PASS fresh live sample and direct/relay/searching");
#ifdef _WIN32
    CHECK(open_live() < 0, "second publisher must not displace the first");
    CHECK(read_live(&got,id,&policy), "original publisher still accessible");
    puts("PASS concurrent Windows publisher excluded");
#endif
    s.local_network = 0;
    CHECK(write_live(fd,&s) && read_live(&got,id,&policy) &&
          !strcmp(connection_label(got.path[3],got.local_network,1),"no-uplink"), "changed state");
    s.local_network = -1;
    CHECK(write_live(fd,&s) && read_live(&got,id,&policy) &&
          !strcmp(connection_label(got.path[3],got.local_network,1),"unknown"), "unknown state");
    policy.version[0]='8';
    CHECK(!read_live(&got,id,&policy), "reject different roster");
    policy.version[0]='7';
    id[0]++;
    CHECK(!read_live(&got,id,&policy), "reject different network");
    id[0]--;
    puts("PASS changed states, network and revision isolation");
#ifndef _WIN32
    CHECK(!ftruncate(fd,sizeof s - 1) && !read_live(&got,id,&policy), "truncated names");
    CHECK(!ftruncate(fd,offsetof(LiveStatus,hosts)) && read_live(&got,id,&policy) &&
          !got.hosts[1][0], "previous live view has no hostname");
    uint8_t old_score[648];
    memset(old_score,1,sizeof old_score);
    CHECK(!ftruncate(fd,offsetof(LiveStatus,metrics)) &&
          pwrite(fd,old_score,sizeof old_score,offsetof(LiveStatus,metrics))==sizeof old_score &&
          read_live(&got,id,&policy) && !memcmp(got.metrics,s.metrics,sizeof s.metrics),
          "ignore unversioned score and retain connection");
    CHECK(!ftruncate(fd,offsetof(LiveStatus,metrics)) && read_live(&got,id,&policy), "legacy status");
    CHECK(!ftruncate(fd,offsetof(LiveStatus,local_network)), "legacy length");
    CHECK(read_live(&got,id,&policy) && got.local_network == -1, "older Unix writer");
    CHECK(!ftruncate(fd,offsetof(LiveStatus,local_network)-1) && !read_live(&got,id,&policy), "reject truncated record");
#endif
    CHECK(!close(fd), "close publisher");
    CHECK(!read_live(&got,id,&policy), "closed publisher is not live");
#ifdef _WIN32
    CHECK(access(live_file,0) != 0, "Windows record was not deleted on close");
#endif
    CHECK(record_write(live_file,&s,sizeof s,0), "create intact but unlocked record");
    CHECK(!read_live(&got,id,&policy), "reject unlocked stale data");
    CHECK(!unlink(live_file) && !chdir("..") && !rmdir(dir), "clean test directory");
    puts("PASS writer close, stale record rejection and cleanup");
    return 0;
}
