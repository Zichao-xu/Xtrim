// A single optional DERP transport for all signed peers. The CLI owns TLS
// and the ephemeral relay key. Only encrypted offers can bind a routing key.
#include "transport.h"
#include <spawn.h>
#include <signal.h>
#include <sys/wait.h>
#ifdef __APPLE__
#include <crt_externs.h>
#define environ (*_NSGetEnviron())
#else
extern char **environ;
#endif

static struct {
    uint8_t key[32], expected[32];
    int bound, pending;
    int64_t advertise, check, alive;
} route[SLOTS];
static int channel = -1, ready;
static pid_t child;
static uint8_t local[33] = {'D'};
static int64_t retry;

void derp_reset(int i) { memset(route + i, 0, sizeof route[i]); }
void derp_close(void) {
    if (child > 0) {
        kill(child, SIGTERM);
        while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
    }
    child = ready = 0;
    if (channel >= 0) close(channel);
    channel = -1;
    memset(route, 0, sizeof route);
}
static void start(void) {
    int pair[2];
    retry = now + 10000;
    if (socketpair(AF_UNIX, SOCK_DGRAM, 0, pair)) return;
    channel = nonblock(pair[0]);
    posix_spawn_file_actions_t actions;
    if (channel >= 0 && !posix_spawn_file_actions_init(&actions)) {
        char *args[] = {(char *)options.derp_client, "--mesh-derp-fd", (char *)options.derp, NULL};
        pid_t pid;
        if (!posix_spawn_file_actions_adddup2(&actions, pair[1], 3) &&
            (pair[1] == 3 || !posix_spawn_file_actions_addclose(&actions, pair[1])) &&
            !posix_spawn(&pid, args[0], &actions, NULL, args, environ)) child = pid;
        posix_spawn_file_actions_destroy(&actions);
    }
    close(pair[1]);
    if (!child) derp_close();
}
void derp_bind(int i, const uint8_t *key) {
    if (!options.derp || !ready || !memcmp(key, local + 1, 32) ||
        !memcmp(key, (uint8_t[32]){0}, 32)) return;
    for (int j = 0; j < network->count; j++)
        if (route[j].bound && !memcmp(route[j].key, key, 32)) return;
    derp_reset(i);
    memcpy(route[i].key, key, 32);
    route[i].bound = 1;
}
static int write_packet(int i, const uint8_t *data, size_t n) {
    uint8_t packet[32 + 2048];
    if (n > 2048 || !route[i].bound) return 0;
    memcpy(packet, route[i].key, 32);
    memcpy(packet + 32, data, n);
    return send(channel, packet, n + 32, 0) == (ssize_t)(n + 32);
}
int derp_send(int i, const uint8_t *data, size_t n) {
    return now < route[i].alive && write_packet(i, data, n);
}
void derp_check(int i, int direct) {
    if (!ready || i == upstream) return;
    if (now >= route[i].advertise) {
        offer(i, local, sizeof local);
        route[i].advertise = now + (route[i].alive > now ? 10000 : 1000);
    }
    if (direct || !route[i].bound || now < route[i].check) return;
    uint8_t ping[33] = {'?'};
    randombytes(ping + 1, 32);
    filter_tag(route[i].expected, i, ping + 1, 'D');
    route[i].pending = write_packet(i, ping, sizeof ping);
    route[i].check = now + 1000;
}
void derp_tick(void) {
    if (!options.derp) return;
    if (child && waitpid(child, NULL, WNOHANG) == child) {
        child = 0;
        derp_close();
        puts("DERP disconnected");
    }
    if (channel < 0 && now >= retry) start();
    if (channel < 0) return;
    for (int j = 0; j < 64; j++) {
        uint8_t packet[32 + 2049], *b = packet + 32;
        ssize_t n = recv(channel, packet, sizeof packet, 0);
        if (n <= 0) break;
        if (!ready && n == 32) {
            memcpy(local + 1, packet, 32);
            ready = 1;
            continue;
        }
        n -= 32;
        if (!ready || n <= 0 || n > 2048) continue;
        int i = 0;
        while (i < network->count && (!route[i].bound || memcmp(packet, route[i].key, 32))) i++;
        if (i == network->count) continue;
        if (n == 33 && *b == '?') {
            uint8_t reply[33] = {'!'};
            filter_tag(reply + 1, i, b + 1, 'D');
            write_packet(i, reply, sizeof reply);
        } else if (n == 33 && *b == '!' && route[i].pending &&
                   !axis_ct_compare(b + 1, route[i].expected, 32)) {
            if (route[i].alive <= now) printf("%s DERP path verified\n", network->nodes[i].ip);
            route[i].alive = now + 3000;
            route[i].pending = 0;
        } else if (*b >= 1 && *b <= 6 && now < route[i].alive) {
            deliver(i, b, n);
        }
    }
}
