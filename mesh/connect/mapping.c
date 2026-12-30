// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// Only an explicitly chosen IPv4 gateway may receive mapping requests.
// Run blocking router APIs outside the forwarding loop.
#include "paths.h"
#include <pthread.h>
#include <miniupnpc.h>
#include <upnpcommands.h>

typedef struct {
    uint8_t endpoint[6];
    uint32_t seconds;
    int64_t held_until; // latest end of an acknowledged automatic lease
} Lease;
static struct {
    Addr router, local;
    uint8_t nonce[12], internal[2];
    int fd, channel[2];
    pthread_t thread;
    struct UPNPUrls urls;
    struct IGDdatas data;
} gw;
static int pinned(const char *url) {
    if (!url || strncmp(url, "http://", 7)) return 0;
    url += 7;
    size_t len = strlen(host->gateway);
    if (strncmp(url, host->gateway, len)) return 0;
    url += len;
    if (*url == ':') {
        size_t digits = strspn(++url, "0123456789");
        if (!digits || digits > 5 || atoi(url) > 65535) return 0;
        url += digits;
    }
    return *url == '/';
}
static int upnp(Lease *l, unsigned life) {
    const char *service = gw.data.first.servicetype;
    char host[16], ext[16], number[6], seconds[12];
    inet_ntop(AF_INET, ipbytes(&gw.local), host, sizeof host);
    if (!gw.urls.controlURL) {
        int error;
        struct UPNPDev *list = upnpDiscover(1500, host, NULL, 0, 0, 2, &error);
        for (struct UPNPDev *d = list; d; d = d->pNext) {
            if (!pinned(d->descURL)) continue;
            if (UPNP_GetIGDFromUrl(d->descURL, &gw.urls, &gw.data, NULL, 0) &&
                pinned(gw.urls.controlURL)) break;
            FreeUPNPUrls(&gw.urls);
            memset(&gw.urls, 0, sizeof gw.urls);
        }
        freeUPNPDevlist(list);
    }
    const char *url = gw.urls.controlURL;
    if (!pinned(url)) return 0;
    if (life && !strncmp(service, "urn:schemas-upnp-org:service:WANIPConnection:", 45))
        printf("IGD WANIPConnection v%d\n", atoi(service + 45));
    snprintf(number, sizeof number, "%u", gw.internal[0] * 256u + gw.internal[1]);
    if (!life) return !UPNP_DeletePortMapping(url, service, number, "UDP", NULL);
    snprintf(seconds, sizeof seconds, "%u", life);
    if (UPNP_GetExternalIPAddress(url, service, ext) || inet_pton(AF_INET, ext, l->endpoint) != 1 ||
        UPNP_AddPortMapping(url, service, number, number, host, "Xtrim", "UDP", NULL, seconds))
        return 0;
    memcpy(l->endpoint + 4, gw.internal, 2);
    l->seconds = life;
    return 1;
}
static int exchange(uint8_t *b, size_t len, size_t expected) {
    struct pollfd p = {gw.fd, POLLIN, 0};
    uint8_t r[1100];
    for (int wait = 250; wait <= 1000; wait *= 2) {
        if (send(gw.fd, b, len, 0) != (ssize_t)len || poll(&p, 1, wait) <= 0) continue;
        ssize_t n = recv(gw.fd, r, sizeof r, 0);
        if (n < (ssize_t)expected || r[0] != b[0] || r[1] != (128 | b[1]) || r[2] || r[3]) continue;
        memcpy(b, r, expected);
        return 1;
    }
    return 0;
}
static int map_udp(Lease *l, unsigned life, int pcp) {
    uint8_t b[60] = {0};
    uint32_t seconds = htonl(life);
    if (pcp) {
        b[0] = 2;
        b[1] = 1;
        memcpy(b + 4, &seconds, 4);
        b[18] = b[19] = 255;
        memcpy(b + 20, ipbytes(&gw.local), 4);
        memcpy(b + 24, gw.nonce, 12);
        b[36] = IPPROTO_UDP;
        memcpy(b + 40, gw.internal, 2);
        memcpy(b + 42, l->endpoint + 4, 2);
        if (!exchange(b, 60, 60) || memcmp(b + 24, gw.nonce, 12) || b[36] != IPPROTO_UDP ||
            memcmp(b + 40, gw.internal, 2) ||
            memcmp(b + 44, "\0\0\0\0\0\0\0\0\0\0\xff\xff", 12)) return 0;
        memcpy(l->endpoint, b + 56, 4);
        memcpy(l->endpoint + 4, b + 42, 2);
        memcpy(&seconds, b + 4, 4);
    } else {
        if (life) {
            if (!exchange(b, 2, 12)) return 0;
            memcpy(l->endpoint, b + 8, 4);
        }
        b[1] = 1;
        memcpy(b + 4, gw.internal, 2);
        memcpy(b + 6, l->endpoint + 4, 2);
        memcpy(b + 8, &seconds, 4);
        if (!exchange(b, 12, 16) || memcmp(b + 8, gw.internal, 2)) return 0;
        memcpy(l->endpoint + 4, b + 10, 2);
        memcpy(&seconds, b + 12, 4);
    }
    l->seconds = ntohl(seconds);
    return !life || (l->seconds && (l->endpoint[4] || l->endpoint[5]));
}
static void *worker(void *unused) {
    Lease l = {0};
    char op;
    const char *modes[] = {"pcp", "pmp", "upnp"};
    const int providers = sizeof modes / sizeof *modes;
    int chosen = -1;
    int automatic = !strcmp("auto", host->mapping);
    while (recv(gw.channel[1], &op, 1, 0) == 1) {
        if (!op && chosen < 0) break;
        // Renew with the same protocol while the gateway may still hold
        // our lease. Once it expires, retry the authorized providers.
        int first = 0;
        if (op && automatic && chosen >= 0 && millis() >= l.held_until) {
            // A failed renewal already tried this provider. Give the
            // next one a chance before retrying the failed protocol.
            if (!l.seconds) first = (chosen + 1) % providers;
            chosen = -1;
            l = (Lease){0};
            FreeUPNPUrls(&gw.urls);
            memset(&gw.urls, 0, sizeof gw.urls);
        }
        unsigned life = op ? host->lease : 0;
        l.seconds = 0;
        for (int j = 0; j < providers; j++) {
            int i = (first+j) % providers;
            if (chosen >= 0 ? chosen != i : !automatic && strcmp(modes[i], host->mapping))
                continue;
            if (i == 2 ? upnp(&l, life) : map_udp(&l, life, i == 0)) {
                chosen = i;
                // millis() rounds down. Use the next whole tick as the
                // upper bound on receipt before switching providers.
                if (automatic) l.held_until = millis() + 1 + l.seconds * 1000LL;
                printf("%s %s (%u s)\n", modes[i], op ? "lease obtained" : "release acknowledged", l.seconds);
                break;
            }
            printf("%s mapping unavailable\n", modes[i]);
            l.seconds = 0;
        }
        if (!op || send(gw.channel[1], (const char *)&l, sizeof l, 0) != sizeof l) break;
    }
    FreeUPNPUrls(&gw.urls);
    return NULL;
}
static int busy, started;
static int64_t renew, expires, next, requested;
static Lease current;
static uint8_t external[4];
static int64_t witness_until;
void connect_witness(const uint8_t *address) {
    if (!address && !started) renew = 0;
    witness_until = !address ? 0 : relay.up ? INT64_MAX : now + PATH_LEASE_MS;
    if (address) memcpy(external, address, 4);
}
// HintMessage uses port first. An approved router's lease may replace
// the observed port only on the same authenticated outside address.
void mapping_hint(uint8_t endpoint[6]) {
    if (!host->mapping || now >= witness_until || now >= expires ||
        memcmp(current.endpoint,external,4) || current.endpoint[4]*256u+current.endpoint[5] < 1024 ||
        ((endpoint[0] || endpoint[1]) && memcmp(endpoint+2,external,4))) return;
    Addr a = {.v4.sin_family=AF_INET};
    memcpy(ipbytes(&a),external,4);
    if (!public_ipv4(&a)) return;
    memcpy(endpoint,current.endpoint+4,2);
    memcpy(endpoint+2,external,4);
}
void mapping_close(void) {
    witness_until = 0;
    renew = expires = next = 0;
    if (!started) return;
    send(gw.channel[0], "", 1, 0);
    pthread_join(gw.thread, NULL);
    socket_close(gw.fd);
    socket_close(gw.channel[0]);
    socket_close(gw.channel[1]);
    started = busy = 0;
}
void mapping_refresh(void) {
    if (!started || busy) return;
    puts("Refreshing lease");
    renew = expires = 0;
}
void mapping_tick(void) {
    if (!host->mapping) return;
    if (!started) {
        // An approved gateway is useful only with an outside witness.
        if (now >= witness_until || now < renew || udp[0] < 0) return;
        gw.router.v4.sin_family = AF_INET;
        gw.router.v4.sin_port = htons(5351);
        CHECK(inet_pton(AF_INET, host->gateway, ipbytes(&gw.router)) == 1 && valid_address(&gw.router),
              "invalid mapping gateway");
        socklen_t n = addrsize(0);
        Addr data;
        gw.fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (gw.fd < 0 || connect(gw.fd, &gw.router.sa, n) || getsockname(gw.fd, &gw.local.sa, &n) ||
            getsockname(udp[0], &data.sa, &n)) {
            if (gw.fd >= 0) socket_close(gw.fd);
            renew = now + PATH_LEASE_MS;
            puts("Mapping gateway unavailable, keeping other paths active");
            return;
        }
        memcpy(gw.internal, port(&data), 2);
        randombytes(gw.nonce, 12);
        int pair = !channel_pair(gw.channel, 1);
        if (!pair || pthread_create(&gw.thread, NULL, worker, NULL)) {
            socket_close(gw.fd);
            if (pair) {
                socket_close(gw.channel[0]);
                socket_close(gw.channel[1]);
            }
            renew = now + PATH_LEASE_MS;
            puts("Mapping worker unavailable, keeping other paths active");
            return;
        }
        started = 1;
    }
    Lease result;
    if (busy && recv(gw.channel[0], (char *)&result, sizeof result, MSG_DONTWAIT) == sizeof result) {
        busy = 0;
        renew = now + PATH_LEASE_MS;
        if (result.seconds) {
            current = result;
            renew = requested + (result.seconds < (unsigned)host->lease ? result.seconds : (unsigned)host->lease) * 500LL;
            // Stop advertising at the earliest possible expiry. Switching
            // protocols waits for the later bound measured at receipt.
            expires = requested + result.seconds * 1000LL;
            next = 0;
        } else if (result.held_until && result.held_until < renew) renew = result.held_until;
    }
    if (!busy && now >= renew && send(gw.channel[0], "R", 1, MSG_DONTWAIT) == 1) {
        requested = now;
        busy = 1;
    }
    if (now < next || now >= expires) return;
    next = now + 1000;
    if (now >= witness_until) return;
    if (memcmp(external, current.endpoint, 4)) {
        puts("Possible upstream NAT: gateway and external addresses differ");
        expires = 0;
    } else if (host->mapped) host->mapped(current.endpoint);
}
