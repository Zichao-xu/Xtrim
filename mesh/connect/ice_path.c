// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// One ICE checklist per permitted interface and peer. Only numeric
// UDP candidates in the operator's CIDR cross the signalling boundary.
#include "paths.h"
#ifndef _WIN32
#include <ifaddrs.h>
#endif

#include <juice/juice.h>
#include "agent.h"
#include <limits.h>

typedef struct {
    char kind, host[16], service[6], user[64], password[128];
} Candidate;
typedef struct Lane {
    struct Lane *next;
    juice_agent_t *agent;
    char name[IFNAMSIZ], address[16];
    uint32_t mask;
    int channel[2], configured, received;
    int64_t sent, alive, ping;
    Candidate local, remote;
    uint8_t challenge[32];
    int reflexive;
} Lane;
static struct {
    Lane *lanes, *best;
    int64_t retry;
    int enabled, direct;
} ice[SLOTS];
static uint32_t prefix, mask;
static juice_turn_server_t turn;
static unsigned ice_link;
int ice_allowed(void) {
    return !host->protect || (host->uplinks && host->primary_link && *host->primary_link &&
           host->pin_link && (host->ice || host->turn));
}
int ice_protect_socket(uintptr_t fd, int family) {
    if (!host) return 0;
    if (!host->protect) return 1;
    return family == AF_INET && fd <= INT_MAX && ice_allowed() &&
           host->pin_link((int)fd,*host->primary_link);
}
void ice_rebind(void) {
    if (!host->primary_link || ice_link == *host->primary_link) return;
    ice_link = *host->primary_link;
    for (int i=0; i<npeers; i++) ice_close(i);
}
static const char *type(void) { return host->turn ? "relay" : "host"; }
static int allowed(const char *address) {
    Addr a = {0};
    a.v4.sin_family = AF_INET;
    if (inet_pton(AF_INET, address, ipbytes(&a)) != 1 || !valid_address(&a) ||
        (a.v4.sin_addr.s_addr & mask) != prefix) return 0;
    return !inner_address(&a);
}
void ice_init(void) {
    ice_link = host->primary_link ? *host->primary_link : 0;
    if (!host->ice && !host->turn) {
        juice_set_log_level(JUICE_LOG_LEVEL_NONE);
        return;
    }
    char addr[16], tail;
    unsigned bits = 0;
    if (host->ice) CHECK(sscanf(host->ice, "%15[0-9.]/%2u%c", addr, &bits, &tail) == 2 && bits && bits <= 32 &&
          inet_pton(AF_INET, addr, &prefix) == 1, "expected --ice-net IPv4/prefix");
    if (bits) mask = htonl(UINT32_MAX << (32-bits));
    prefix &= mask;
    juice_set_log_level(JUICE_LOG_LEVEL_NONE);
    if (!host->turn) return;
    static char server[16], user[128], pass[256];
    unsigned port;
    CHECK(sscanf(host->turn, "%15s %5u %127s %255s %c", server, &port, user, pass, &tail) == 4 &&
          allowed(server) && port && port <= 65535, "expected private TURN settings: IPv4 port user password");
    if (!host->ice) {
        // A provisioned server alone authorizes only that relay address.
        mask = UINT32_MAX;
        prefix = inet_addr(server);
    }
    turn = (juice_turn_server_t){server, user, pass, port};
}
// libjuice closes its socket without sending Refresh(0). Use its own TURN
// encoder and authenticated allocation before destroying the pinned agent.
static void relinquish(juice_agent_t *agent) {
    if (!agent->conn_impl) return;
    conn_lock(agent);
    for (int i = 0; i < agent->entries_count; i++) {
        agent_stun_entry_t *e = agent->entries + i;
        if (!e->turn || !*e->turn->credentials.nonce) continue;
        stun_message_t msg = {0};
        msg.msg_class = STUN_CLASS_REQUEST;
        msg.msg_method = STUN_METHOD_REFRESH;
        msg.lifetime_set = true;
        msg.credentials = e->turn->credentials;
        randombytes(msg.transaction_id, sizeof msg.transaction_id);
        char b[1232];
        int n = stun_write(b, sizeof b, &msg, e->turn->password);
        if (n > 0 && agent_direct_send(agent, &e->record, b, n, 0) == n)
            puts("TURN release requested");
    }
    conn_unlock(agent);
}
void ice_close(int i) {
    while (ice[i].lanes) {
        Lane *l = ice[i].lanes;
        ice[i].lanes = l->next;
        if (host->turn) relinquish(l->agent);
        juice_destroy(l->agent);
        socket_close(l->channel[0]);
        socket_close(l->channel[1]);
        axis_wipe(l, sizeof *l);
        free(l);
    }
    ice[i].best = NULL;
    ice[i].enabled = 0;
}
static void receive(juice_agent_t *a, const char *data, size_t n, void *ctx) {
    Lane *l = ctx;
    if (n && n <= 2048) send(l->channel[1], data, n, MSG_DONTWAIT);
}
static void gather(int i, struct ifaddrs *it) {
    Lane *l = calloc(1, sizeof *l);
    if (!l) return;
    juice_config_t cfg = {.user_ptr = l, .cb_recv = receive};
    if (it) {
        struct sockaddr_in *a = (struct sockaddr_in *)it->ifa_addr;
        inet_ntop(AF_INET, &a->sin_addr, l->address, sizeof l->address);
        if (!allowed(l->address)) { free(l); return; }
        if (!host->ice &&
            memcmp(&a->sin_addr, peers[self].v4[0], 4)) { free(l); return; }
        cfg.bind_address = l->address;
        l->mask = ((struct sockaddr_in *)it->ifa_netmask)->sin_addr.s_addr;
    } else {
        cfg.turn_servers = &turn;
        cfg.turn_servers_count = 1;
        if (host->protect) cfg.bind_address = "0.0.0.0"; // IPv4-only protected exit
    }
    snprintf(l->name, sizeof l->name, "%s", it ? it->ifa_name : "TURN");
    if (channel_pair(l->channel, 0)) { free(l); return; }
    l->agent = juice_create(&cfg);
    if (!l->agent || juice_gather_candidates(l->agent)) {
        if (l->agent) juice_destroy(l->agent);
        socket_close(l->channel[0]);
        socket_close(l->channel[1]);
        free(l);
        return;
    }
    l->next = ice[i].lanes;
    ice[i].lanes = l;
}
void ice_start(int i) {
    if (!ice_allowed()) return;
    // The volunteer cannot signal itself. Its own paired tunnel can
    // exchange explicitly permitted candidates like any other peer.
    if (i == relay.peer && (!host->paired_offer || (host->turn ? !connect_tcp_ready(i) : !host->ice))) return;
    if (!host->ice && !host->turn && !usable_v4(peers[i].v4[0])) return;
    ice[i].enabled = 1;
    ice[i].retry = now + 15000;
    if (ice[i].lanes) return;
    if (host->turn) { gather(i, NULL); return; }
    struct ifaddrs *list;
    if (getifaddrs(&list)) return;
    for (struct ifaddrs *p = list; p; p = p->ifa_next) {
        if (!p->ifa_addr || !p->ifa_netmask || p->ifa_addr->sa_family != AF_INET ||
            !(p->ifa_flags & IFF_UP) || (p->ifa_flags & IFF_LOOPBACK)) continue;
        if (host->protect) {
#ifdef _WIN32
            unsigned index = p->index;
#else
            unsigned index = if_nametoindex(p->ifa_name);
#endif
            if (index != *host->primary_link) continue;
        }
        gather(i,p);
    }
    freeifaddrs(list);
}
static int parse(const char *line, Candidate *c, int *reflexive) {
    char kind[16];
    if (sscanf(line, "a=candidate:%*s 1 UDP %*u %15[0-9.] %5[0-9] typ %15s",
                  c->host, c->service, kind) != 3 || !allowed(c->host)) return 0;
    if (reflexive) {
        *reflexive = !host->turn && !strcmp(kind, "prflx");
        if (*reflexive) return 1;
    }
    return !strcmp(kind, type());
}
static int describe(Lane *l) {
    Candidate *c = &l->local;
    if (c->kind) return 1;
    char sdp[JUICE_MAX_SDP_STRING_LEN];
    if (juice_get_local_description(l->agent, sdp, sizeof sdp)) return 0;
    if (sscanf(sdp, "a=ice-ufrag:%63s a=ice-pwd:%127s", c->user, c->password) != 2) return 0;
    for (char *line = sdp; (line = strstr(line, "a=candidate:")); line++)
        if (parse(line, c, NULL) && (host->turn || !strcmp(l->address, c->host))) {
            c->kind = host->turn ? 'R' : 'I';
            return 1;
        }
    return 0;
}
static int field(const char *s, size_t cap) {
    size_t n = strnlen(s, cap);
    return n && n < cap && strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/") == n;
}
void ice_receive(int i, const uint8_t *data, size_t n) {
    Candidate c;
    if (n != sizeof c || *data != (host->turn ? 'R' : 'I')) return;
    memcpy(&c, data, n);
    if (c.host[15] || c.service[5] || !allowed(c.host) || !field(c.user, sizeof c.user) ||
        !field(c.password, sizeof c.password) || strspn(c.service, "0123456789") != strlen(c.service) ||
        atoi(c.service) < 1024 || atoi(c.service) > 65535) return;
    if (!host->ice && !host->turn) {
        uint32_t ip = inet_addr(c.host);
        if (memcmp(&ip, peers[i].v4[0], 4)) return;
    }
    if (host->turn && !ice[i].direct && !ice[i].enabled) ice_start(i);
    for (Lane *l = ice[i].lanes; l; l = l->next) {
        if (l->configured) continue;
        if (!host->turn && ice[i].lanes->next && ((inet_addr(l->address) ^ inet_addr(c.host)) & l->mask)) continue;
        char sdp[512];
        snprintf(sdp, sizeof sdp, "a=ice-ufrag:%s\r\na=ice-pwd:%s\r\na=candidate:1 1 UDP 1 %s %s typ %s\r\na=end-of-candidates\r\n",
                 c.user, c.password, c.host, c.service, type());
        if (!juice_set_remote_description(l->agent, sdp)) {
            l->remote = c;
            l->configured = 1;
        }
        return;
    }
}
static int selected(Lane *l) {
    char a[256], b[256];
    Candidate c;
    return !juice_get_selected_candidates(l->agent, a, sizeof a, b, sizeof b) &&
           parse(a, &c, NULL) && !strcmp(c.host, l->local.host) && !strcmp(c.service, l->local.service) &&
           parse(b, &c, &l->reflexive) && !strcmp(c.host, l->remote.host) && !strcmp(c.service, l->remote.service);
}
void ice_tick(int i, int direct) {
    ice[i].direct = direct;
    // Gather concurrently for an explicitly permitted host network.
    // Candidate credentials still require an authenticated channel.
    if (!direct && !ice[i].enabled && host->paired_offer &&
        (host->turn ? connect_tcp_ready(i) : host->ice != NULL)) ice_start(i);
    if (!ice[i].enabled) return;
    if (direct) {
        if (ice[i].lanes) { ice_close(i); puts("ICE released"); }
        ice[i].enabled = !host->turn;
        ice[i].retry = now;
        return;
    }
    if (!ice[i].lanes && now >= ice[i].retry) ice_start(i);
    Lane *best = NULL;
    for (Lane *l = ice[i].lanes; l; l = l->next) {
        if (now >= l->sent && describe(l)) {
            offer(i, &l->local, sizeof l->local);
            l->sent = now + 1000;
        }
        // Checks may arrive before the offer. Accept a peer-reflexive
        // label only for the exact tuple in that authenticated offer.
        if (!l->configured || !selected(l)) continue;
        if (now >= l->ping) {
            uint8_t check[33] = {'?'};
            randombytes(check + 1, 32);
            filter_tag(l->challenge, i, check + 1, '?');
            juice_send(l->agent, (char *)check, sizeof check);
            l->ping = now + 350;
        }
        for (int j = 0; j < 64; j++) {
            uint8_t b[2048];
            ssize_t n = recv(l->channel[0], b, sizeof b, MSG_DONTWAIT);
            if (n <= 0) break;
            if (n == 33 && *b == '?') {
                uint8_t reply[33] = {'!'};
                filter_tag(reply + 1, i, b + 1, '?');
                juice_send(l->agent, (char *)reply, sizeof reply);
                continue;
            }
            if (n == 33 && *b == '!' && !axis_ct_compare(b + 1, l->challenge, 32)) {
                l->alive = now + 1050;
                continue;
            }
            if (*b < 1 || *b > 6) continue;
            host->receive(i, b, n);
            if (!l->received) {
                printf("ICE received ciphertext %s to %s via %s\n", type(), l->reflexive ? "prflx" : type(), l->name);
                l->received = 1;
            }
        }
        if (now < l->alive && (!best || l == ice[i].best)) best = l;
    }
    if (best && best != ice[i].best) printf("ICE selected %s\n", best->name);
    ice[i].best = best;
}
int ice_direct(int i) {
    return !host->turn && ice[i].best && now < ice[i].best->alive;
}
int ice_send(int i, const uint8_t *b, size_t n) {
    if (host->turn && !ice[i].enabled && relay.up && connect_known(i)) ice_start(i);
    Lane *l = ice[i].best;
    if (!l || now >= l->alive || juice_send(l->agent, (const char *)b, n)) return 0;
    return host->turn ? CONNECT_RELAY : 1;
}
