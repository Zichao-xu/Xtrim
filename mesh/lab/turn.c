// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Isolated private_fallback.py fixture, using the pinned libjuice with its server enabled.
// j=mesh/native/build/libjuice-$(awk '$1=="fetch" && $2=="libjuice" {print $3}' mesh/connect/deps.sh)
// zig cc -target x86_64-linux-musl -O2 -static -pthread -DJUICE_STATIC -DUSE_NETTLE=0 -I"$j/include" -I"$j/include/juice" -I"$j/src" mesh/lab/turn.c "$j"/src/*.c -o /tmp/xt46-turn
#include <juice/juice.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    FILE *input = argc == 2 ? fopen(argv[1], "r") : NULL;
    char address[16], user[128], password[256], extra;
    unsigned port;
    if (!input || fscanf(input, "%15s %5u %127s %255s %c", address, &port, user, password, &extra) != 4 ||
        strcmp(address, "172.23.45.3") || !port || port > 65535) return 2;
    fclose(input);
    sigset_t stop;
    sigemptyset(&stop);
    sigaddset(&stop, SIGINT);
    sigaddset(&stop, SIGTERM);
    if (pthread_sigmask(SIG_BLOCK, &stop, NULL)) return 1;
    juice_server_credentials_t pair = {.username=user, .password=password, .allocations_quota=2};
    juice_server_config_t config = {
        .bind_address=address, .external_address=address, .port=port, .realm="xtrim-lab",
        .credentials=&pair, .credentials_count=1
    };
    juice_set_log_level(JUICE_LOG_LEVEL_NONE);
    juice_server_t *server = juice_server_create(&config);
    if (!server || juice_server_get_port(server) != port) return 1;
    puts("ready");
    fflush(stdout);
    int sig;
    int rc = sigwait(&stop, &sig);
    juice_server_destroy(server);
    return rc != 0;
}
