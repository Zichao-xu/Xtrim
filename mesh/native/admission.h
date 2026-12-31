// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// The invitation is a bearer secret. Send it privately. One process holds
// one live invitation. Neither the passphrase nor the token is an argument.
#include <time.h>
#include <signal.h>
typedef struct {
    uint8_t magic[4], until[8], admin[32], secret[32];
    Hints hints, via;
    uint8_t mapped[6]; // UDP port then IPv4, network byte order
} Ticket;
typedef struct {
    uint8_t id[32];
    Public auth;
    Hints hints;
    uint8_t sig[AXIS_DSA_SIG];
} Application;
typedef struct {
    uint8_t salt[32], data[sizeof(Application)], mac[16], proof[AXIS_DSA_SIG];
} Request;
#define DIRECT_REQUEST offsetof(Request, proof)
typedef struct { Ticket ticket; uint8_t serial[32], seed[32]; } PrivateInvite;
static int delegated(const Ticket *t) { return t->magic[3] == '9'; }
static size_t request_bytes(const Ticket *t) { return delegated(t) ? sizeof(Request) : DIRECT_REQUEST; }
static uint64_t expiry(const Ticket *t) {
    uint64_t n = 0;
    for (int j = 7; j >= 0; j--) n = (n << 8) | t->until[j];
    return n;
}
static int transfer(int fd, void *data, size_t n, int writing, uint64_t until) {
    char *p = data;
    // Bound one slow client by the existing transport login deadline.
    int64_t deadline = millis() + 5000;
    while (n && (uint64_t)time(NULL) < until && millis() < deadline) {
        struct pollfd f = {fd, writing ? POLLOUT : POLLIN, 0};
        if (poll(&f, 1, 50) < 0) return 0;
        if (!f.revents) continue;
        int count = writing ? send(fd, p, n, 0) : recv(fd, p, n, 0);
        if (count < 0 && socket_again()) continue;
        if (count <= 0) return 0;
        n -= count;
        p += count;
    }
    return !n;
}
static int request_box(Request *r, Application *app, const Ticket *t, int seal) {
    axis_aead a;
    uint8_t key[32];
    if (seal) randombytes(r->salt, sizeof r->salt);
    axis_hmac(key, t->secret, 32, "AXIS join v6", sizeof("AXIS join v6") - 1, r->salt, 32);
    CHECK(!axis_aead_init(&a, key), "cannot prepare invitation");
    axis_wipe(key, sizeof key);
    int ok = 1;
    if (seal)
        axis_aead_seal(&a, 0, t->admin, 32, r->data, (uint8_t *)app, sizeof *app, r->mac);
    else
        ok = !axis_aead_open(&a, 0, t->admin, 32, (uint8_t *)app, r->data, sizeof *app, r->mac);
    axis_aead_wipe(&a);
    return ok;
}
// A response key is unique to this request. Encrypt the signed roster
// too: outsiders should not learn the other members or their addresses.
static struct { uint8_t data[sizeof(Wire)], mac[16]; } box;
static int response_box(Bundle *out, const Request *r, const Ticket *t, int seal) {
    axis_aead a;
    uint8_t key[32];
    axis_hmac(key, t->secret, 32, "AXIS reply v6", sizeof("AXIS reply v6") - 1, r->salt, 32);
    CHECK(!axis_aead_init(&a, key), "cannot prepare admission");
    axis_wipe(key, sizeof key);
    int ok = 1;
    if (seal) {
        pack(&wire, out);
        axis_aead_seal(&a, 0, r->mac, sizeof r->mac, box.data, (uint8_t *)&wire, sizeof wire, box.mac);
    } else {
        ok = !axis_aead_open(&a, 0, r->mac, sizeof r->mac, (uint8_t *)&wire, box.data, sizeof wire, box.mac) && unpack(out, &wire, sizeof wire);
    }
    axis_aead_wipe(&a);
    return ok;
}
static int listen_on(Addr a) {
    int f = a.sa.sa_family == AF_INET6;
    int fd = nonblock(socket(family(f), SOCK_STREAM, 0)), one = 1;
    if (fd < 0) return -1;
#ifndef _WIN32
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
#endif
    if (f) setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&one, sizeof one);
    if (!bind(fd, &a.sa, addrsize(f)) && !listen(fd, 1)) return fd;
    socket_close(fd);
    return -1;
}
static int listener_for(int f) {
    Addr a = {0};
    a.sa.sa_family = family(f);
    *port(&a) = htons(SYNC_PORT);
    return listen_on(a);
}
#include "invite_relay.h"
#include "invite_udp.h"
static void add_member(const Application *app, SigningKey *admin) {
    next = b;
    Policy *p = &next.p;
    Card card = {.auth = app->auth};
    hex(card.key, app->id, sizeof app->id);
    // Admitted before, but the reply was lost. Send the same signed roster again.
    for (int i = 0; i < p->count; i++)
        if (!strcmp(p->nodes[i].key, card.key) && !memcmp(&p->nodes[i].auth, &card.auth, sizeof card.auth)) {
            axis_wipe(admin, sizeof *admin);
            return;
        }
    card.hints = app->hints;
    assign_ip(card.ip, p);
    int i = p->count++;
    while (i && compare(&card, &p->nodes[i-1]) < 0) {
        p->nodes[i] = p->nodes[i-1];
        p->info[i] = p->info[i-1];
        i--;
    }
    p->nodes[i] = card;
    p->info[i] = peer_info(&card);
    p->delegation = (Delegation){0};
    seal_roster(&next, admin, &b.p);
}
static void commit_change(int busy) {
    if (busy) {
        CHECK(access("proposal", F_OK) && errno == ENOENT, "an admission is pending");
        // The running member is the only writer of its network file.
        save_exact("proposal.tmp", &next, sizeof next);
        CHECK(!rename("proposal.tmp", "proposal"), "cannot submit signed admission");
        int64_t end = millis() + 5000;
        while (!access("proposal", F_OK) && millis() < end) {
#ifdef _WIN32
            Sleep(50);
#else
            usleep(50000);
#endif
        }
        read_bundle("network", &b, 1);
        CHECK(!memcmp(&b, &next, sizeof b), "local update unconfirmed; check signed members");
    } else persist(&next);
}
// field "exit" sets the exit role and its fallback endpoint, "subnet" the routed private network;
// NULL withdraws the member.
static void change_member(const char *ip, int busy, const char *field, const char *value) {
    read_bundle("network", &b, 1);
    verify(&b);
    int i = member_index(&b.p, ip);
    CHECK(i >= 0 && (field || b.p.count > 1), "expected a current member");
    SigningKey admin;
    admin_key(&admin, "admin.vault", 0);
    next = b;
    Policy *p = &next.p;
    MemberInfo *info = &p->info[i];
    int off = value && !strcmp(value, "off");
    if (field) CHECK(!pledged(p), "finish the outstanding offline invitation first");
    if (field && !strcmp(field, "exit")) {
        CHECK(strlen(value) < sizeof info->endpoint && strcmp(value, "-"), "expected exit IPv4 endpoint");
        memset(info->endpoint, 0, sizeof info->endpoint);
        strcpy(info->endpoint, off ? "-" : value);
        strcpy(info->role, off ? "peer" : "exit");
    } else if (field) {
        CHECK(strlen(value) < sizeof info->subnet && strcmp(value, "-"), "expected a private CIDR");
        memset(info->subnet, 0, sizeof info->subnet);
        strcpy(info->subnet, off ? "-" : value);
    } else {
        int count = --p->count;
        memmove(p->nodes + i, p->nodes + i + 1, (count - i) * sizeof(Card));
        memmove(p->info + i, p->info + i + 1, (count - i) * sizeof(MemberInfo));
        memset(p->nodes + count, 0, sizeof(Card));
        memset(p->info + count, 0, sizeof(MemberInfo));
    }
    // An administrator edit is a checkpoint: it signs the whole roster, including a member a
    // delegate appended, so the delegation goes (docs/mesh-phase-two.md).
    p->delegation = (Delegation){0};
    seal_roster(&next, &admin, &b.p);
    commit_change(busy);
    puts(field ? "Signed route updated. The member's gateway forwards only after xtrim gateway on (OpenWrt) or its own setup."
               : "Signed withdrawal. Offline peers must receive the update before they can enforce it.");
}
#include "offline.h"
// Two TCP listeners, one volunteer, two UDP sockets and one
// pending direct stream per family. An idle dial cannot block UDP.
enum { DIRECT = 5, EVENTS = DIRECT + FAMILIES };
static struct pollfd listeners[EVENTS] = {[0 ... EVENTS - 1] = {-1, POLLIN, 0}};
static void stop_listening(int except) {
    for (int i = 0; i < EVENTS; i++) {
        if (i == except || (int)listeners[i].fd < 0) continue;
        socket_close(listeners[i].fd);
        listeners[i].fd = -1;
    }
}
#ifdef AXIS_PACKET_FLOW
// A provider's own sockets bypass the tunnel, and it hands out one kind of
// invitation. It neither asks another member to forward nor to redeem.
enum { HELPERS = 0 };
#define offer_text(s) flow_ticket(s)
#else
enum { HELPERS = 1 };
#define offer_text(s) (puts(s), fflush(stdout))
#endif
static void invite(int64_t seconds, int busy, int offline, int worker) {
    CHECK(access("proposal", F_OK) && errno == ENOENT, "an admission is pending");
    read_bundle("network", &b, 1);
    verify(&b);
    CHECK(b.p.count < SLOTS, "need a network with a free slot");
    SigningKey admin;
    if (!worker) {
        CHECK(!pledged(&b.p), "an offline invitation is outstanding");
        admin_key(&admin, "admin.vault", 0);
        CHECK(!memcmp(b.p.admin, admin.auth.pk, sizeof b.p.admin), "administrator mismatch");
    }
    Ticket t = {.magic = {'A','X','I','6'}};
    gather_hints(&t.hints);
    axis_sha3(t.admin, b.p.admin, sizeof b.p.admin);
    randombytes(t.secret, 32);
    uint64_t until = (uint64_t)time(NULL) + seconds;
    for (int j = 0; j < 8; j++) t.until[j] = until >> (8*j);
    if (worker) {
        CHECK(busy, "redeemer must be connected");
        open_grant(&t, &admin);
        until = expiry(&t);
    } else if (offline || (HELPERS && busy && !access("redeemer", F_OK))) {
        CHECK(busy, "connect before issuing an offline invitation");
        reserve(&t, &admin);
        return;
    }
    listeners[0].fd = listener_for(0);
    listeners[1].fd = ipv4_only() ? -1 : listener_for(1);
    listeners[2].fd = HELPERS && busy && !worker ? register_invite(&t, &admin) : -1;
    Upload upload = {0};
    randombytes(upload.secret, sizeof upload.secret);
    int available = 0;
    for (int f = 0; f < 2; f++) {
        Addr a = join_addr(&t.hints, f, 0);
        listeners[3+f].fd = join_socket(&a, 1);
    }
    for (int i = 0; i < 5; i++) available |= (int)listeners[i].fd >= 0;
    CHECK((uint64_t)time(NULL) < until, "invitation expired");
    CHECK(available, "cannot listen for admission");
    if ((int)listeners[2].fd >= 0) t.magic[3] = '7';
    if (invite_mapping(listeners[3].fd, t.mapped) && !worker) t.magic[3] = '8';
    CHECK((uint64_t)time(NULL) < until, "invitation expired during discovery");
    char text[sizeof t * 2 + 1];
    hex(text, (uint8_t *)&t, t.magic[3] == '8' ? sizeof t :
        t.magic[3] == '7' ? offsetof(Ticket, mapped) : offsetof(Ticket, via));
    signal_start(t.secret, 0, INT64_MAX, until);
    if (worker) {
        Ready ready = {.hints=t.hints};
        memcpy(ready.serial,b.p.delegation.grant.serial,32);
        memcpy(ready.mapped,t.mapped,6);
        ready_proof(ready.proof,&t,&ready);
        local_record("ready",&ready,sizeof ready);
    } else {
        offer_text(text);
    }
    axis_wipe(text, sizeof text);
    int64_t deadline[FAMILIES] = {0};
    size_t used[FAMILIES] = {0};
    Request tcp[FAMILIES];
    HintMessage reply = {0};
    int64_t punch = 0, stop_at = 0;
    int64_t refresh_at = millis() + PATH_LEASE_MS; // ICE keepalive interval, RFC 8445 §11
    while ((uint64_t)time(NULL) < until) {
#ifdef AXIS_PACKET_FLOW
        CHECK(!flow_stopping(), "invitation withdrawn");
#endif
        if ((worker || t.magic[3] == '8') && millis() >= refresh_at) {
            refresh_mapping(listeners[3].fd);
            refresh_at = millis() + PATH_LEASE_MS;
        }
        for (int f = 0; f < FAMILIES; f++) {
            struct pollfd *pending = &listeners[DIRECT + f];
            if ((int)pending->fd >= 0 && millis() >= deadline[f]) {
                socket_close(pending->fd);
                pending->fd = -1;
            }
        }
        if (signal_tick(NULL, &reply)) {
            signal_stop();
            stop_at = millis() + 5000; // recipient's direct race
        }
        if (millis() < stop_at && millis() >= punch) {
            JoinPacket probe = {0};
            randombytes(probe.salt, sizeof probe.salt);
            for (int f = 0; f < FAMILIES; f++) {
                Addr dst = {0};
                dst.sa.sa_family = family(f);
                if (f) {
                    if (!global_v6(reply.v6)) continue;
                    memcpy(ipbytes(&dst), reply.v6, 16);
                    *port(&dst) = htons(SYNC_PORT);
                } else {
                    memcpy(ipbytes(&dst), reply.mapped+2, 4);
                    memcpy(port(&dst), reply.mapped, 2);
                    if (!public_ipv4(&dst) || ntohs(*port(&dst)) < 1024) continue;
                }
                if ((int)listeners[3+f].fd >= 0) join_send(listeners[3+f].fd, &dst, &t, &probe, 'P', 0);
            }
            punch = millis() + RETRY_MS;
        }
        if (poll(listeners, EVENTS, signal_active() ? 50 : RETRY_MS) <= 0) continue;
        int selected = -1;
        Request *r = tcp;
        for (int i = 3; i <= 4; i++) {
            if (listeners[i].revents & POLLIN && receive_application(listeners[i].fd, &t, &upload)) {
                selected = i;
                r = &upload.request;
                break;
            }
        }
        if (selected < 0) {
            if (listeners[2].revents) {
                selected = 2;
                if (!transfer(listeners[2].fd, r, request_bytes(&t), 0, until)) {
                    socket_close(listeners[2].fd);
                    listeners[2].fd = -1;
                    continue;
                }
            } else {
                for (int f = 0; f < FAMILIES; f++) {
                    struct pollfd *pending = &listeners[DIRECT + f];
                    if (pending->revents) {
                        r = tcp + f;
                        int n = recv(pending->fd, (char *)r + used[f], request_bytes(&t) - used[f], 0);
                        if (n < 0 && socket_again()) continue;
                        if (n <= 0) { deadline[f] = 0; continue; }
                        used[f] += n;
                        if (used[f] == request_bytes(&t)) { selected = DIRECT + f; break; }
                    }
                    if (!(listeners[f].revents & POLLIN)) continue;
                    int fd = nonblock(accept(listeners[f].fd, NULL, NULL));
                    if (fd < 0) continue;
                    if ((int)pending->fd >= 0) socket_close(fd);
                    else { pending->fd = fd; deadline[f] = millis() + 5000; used[f] = 0; }
                }
                if (selected < 0) continue;
            }
        }
        int fd = listeners[selected].fd;
        int datagram = r == &upload.request;
        Application app;
        if (!request_box(r, &app, &t, 0) ||
            (worker ? !redeem_claim(&app,r,&t,&admin) :
             axis_dsa_verify(app.sig, &app, offsetof(Application, sig), "AXIS application v6", app.auth.pk))) {
            if (!datagram) { socket_close(fd); listeners[selected].fd = -1; }
            else memset(upload.have, 0, sizeof upload.have);
            continue;
        }
        stop_listening(selected);
        signal_stop();
        if (!worker) add_member(&app, &admin);
        else axis_wipe(&admin, sizeof admin);
        response_box(&next, r, &t, 1);
        CHECK((uint64_t)time(NULL) < until, "invitation expired");
        commit_change(busy);
        int delivered = datagram ? send_roster(fd, &t, &upload) :
                                   transfer(fd, &box, sizeof box, 1, UINT64_MAX);
        axis_wipe(&t, sizeof t);
        axis_wipe(&upload, sizeof upload);
        stop_listening(-1);
        CHECK(delivered, "admitted but delivery unconfirmed; check signed members");
        puts("Member admitted. Invitation consumed. Administrator locked.");
        return;
    }
    signal_stop();
    axis_wipe(&admin, sizeof admin);
    axis_wipe(&t, sizeof t);
    CHECK(0, "invitation expired");
}
static void accept_invitation(const char *invitation) {
    CHECK(access("network", F_OK) && errno == ENOENT, "already joined");
    Ticket t = {0};
    PrivateInvite v = {0};
    char text[2 * sizeof v + 3];
    if (invitation) {
        CHECK(strlen(invitation) < sizeof text, "invalid invitation length");
        strcpy(text, invitation);
    } else password(text, sizeof text, "Invitation: ");
    int mapped = strlen(text) == sizeof t * 2;
    int assisted = strlen(text) == offsetof(Ticket, mapped) * 2;
    int offline = strlen(text) == sizeof v * 2;
    if (offline) {
        decode((uint8_t *)&v, text, sizeof v);
        t = v.ticket;
        mapped = memcmp(t.mapped, (uint8_t[6]){0}, 6) != 0;
    } else decode((uint8_t *)&t, text, mapped ? sizeof t :
           assisted ? offsetof(Ticket, mapped) : offsetof(Ticket, via));
    axis_wipe(text, sizeof text);
    CHECK(!memcmp(t.magic, offline ? "AXI9" : mapped ? "AXI8" : assisted ? "AXI7" : "AXI6", 4) && expiry(&t) > (uint64_t)time(NULL), "invalid or expired invitation");
    Addr outside = {.v4.sin_family = AF_INET};
    if (mapped) {
        memcpy(port(&outside), t.mapped, 2);
        memcpy(ipbytes(&outside), t.mapped + 2, 4);
        CHECK(public_ipv4(&outside) && ntohs(*port(&outside)) >= 1024, "invalid UDP candidate");
        assisted = memcmp(&t.via, &(Hints){0}, sizeof t.via) != 0;
    }
    SigningKey k;
    credentials("node.pq", &k, 1);
    Application app = {.auth = k.auth};
    axis_node_id(app.id, k.seed);
    member_hints(&app.hints);
    Request r;
    if (offline) {
        Claim c = claim_for(&app,&t,v.serial);
        uint8_t pk[AXIS_DSA_PK], sk[AXIS_DSA_SK];
        invitation_key(pk,sk,v.seed);
        CHECK(!axis_dsa_sign(r.proof,&c,sizeof c,"AXIS bearer v7",sk) &&
              !axis_dsa_sign(app.sig,&c,sizeof c,"AXIS claim v7",k.sk), "cannot sign claim");
        axis_wipe(sk,sizeof sk);
        axis_wipe(v.seed,sizeof v.seed);
    } else CHECK(!axis_dsa_sign(app.sig, &app, offsetof(Application, sig), "AXIS application v6", k.sk),
          "cannot sign join application");
    request_box(&r, &app, &t, 1);
    int ok = 0, attempted = 0, opened = 0;
    for (int hop = 0; hop <= assisted && !ok; hop++) {
        const Hints *h = hop ? &t.via : &t.hints;
        struct pollfd race[4];
        Addr targets[FAMILIES] = {0};
        JoinPacket hello = {0};
        memcpy(hello.salt, r.salt, sizeof r.salt);
        for (int f = 0; f < 2; f++) {
            Addr a = join_addr(h, f, hop);
            int usable = !(f && ipv4_only()) && valid_address(&a) && (f ? global_v6(h->v6) : peer_v4(h->v4, NULL));
            race[f] = (struct pollfd){usable ? dial(a) : -1, POLLOUT, 0};
            if (usable) targets[f] = a;
            if (!f && !hop && mapped) usable = 1;
            Addr local = join_addr(&app.hints, f, 0);
            race[2+f] = (struct pollfd){usable && !hop ? join_socket(&local, 0) : -1, POLLIN, 0};
            attempted |= usable;
            opened |= (int)race[f].fd >= 0 || (int)race[2+f].fd >= 0;
        }
        HintMessage local_hint = {0};
        if (!hop) {
            invite_mapping(race[2].fd, local_hint.mapped);
            if ((int)race[3].fd >= 0 && global_v6(app.hints.v6)) {
                Addr local = {0};
                socklen_t len = sizeof local;
                if (!getsockname(race[3].fd, &local.sa, &len) && *port(&local) == htons(SYNC_PORT))
                    memcpy(local_hint.v6, app.hints.v6, 16);
            }
            if (memcmp(&local_hint, &(HintMessage){0}, sizeof local_hint))
                signal_start(t.secret, 1, millis() + 5000, expiry(&t));
        }
        int64_t start = millis(), deadline = start + 5000, retry = 0;
        int sent = 0;
        int pending[2] = {-1, -1};
        while (!ok && millis() < deadline && (uint64_t)time(NULL) < expiry(&t)) {
#ifdef AXIS_PACKET_FLOW
            if (flow_stopping()) break;
#endif
            signal_tick(&local_hint, NULL);
            if (millis() >= retry) {
                for (int f = 0; f < FAMILIES; f++) {
                    int fd = race[2+f].fd;
                    if (fd < 0) continue;
                    if (f && (int)race[2].fd >= 0 && millis() < start + RETRY_MS) continue;
                    if (targets[f].sa.sa_family) join_send(fd, targets+f, &t, &hello, 'H', 0);
                    if (!f && mapped && !equal(&outside, targets))
                        join_send(fd, &outside, &t, &hello, 'H', 0);
                    sent = 1;
                }
                retry = millis() + RETRY_MS;
            }
            if (!sent && (int)race[0].fd < 0 && (int)race[1].fd < 0 &&
                pending[0] < 0 && pending[1] < 0) break;
            if (poll(race, 4, 50) < 0) break;
            for (int f = 2; f < 4; f++) {
                if (!race[f].revents) continue;
                JoinPacket challenge;
                Addr src = {0};
                if (!join_read(race[f].fd, &src, &t, &challenge) || challenge.kind != 'C' ||
                    memcmp(challenge.salt, r.salt, 32) ||
                    (!equal(&src, targets + f-2) && !(f == 2 && mapped && equal(&src, &outside))) ||
                    connect(race[f].fd, &src.sa, addrsize(f == 3))) continue;
                fprintf(stderr, "Authenticated invitation over UDP IPv%d\n", f == 3 ? 6 : 4);
                ok = download_roster(race[f].fd, &t, &r, &challenge);
                if (ok) puts("Invitation delivered over UDP");
                break;
            }
            for (int f = 0; f < 2 && !ok; f++) {
                if (race[f].revents) {
                    if (race[f].revents & POLLOUT) pending[f] = race[f].fd;
                    else socket_close(race[f].fd);
                    race[f].fd = -1;
                }
                if (pending[f] < 0 || (sent && millis() < start + RETRY_MS)) continue;
                int fd = pending[f];
                pending[f] = -1;
                int ready = 1;
                if (hop) {
                    uint8_t nonce[32], key[32], mac[32];
                    route_key(key, &t);
                    ready = transfer(fd, nonce, 32, 0, expiry(&t));
                    if (ready) {
                        proof(mac, key, nonce);
                        ready = transfer(fd, mac, 32, 1, expiry(&t));
                    }
                    axis_wipe(key, sizeof key);
                }
                if (ready && transfer(fd, &r, request_bytes(&t), 1, expiry(&t)))
                    ok = transfer(fd, &box, sizeof box, 0, expiry(&t)) && response_box(&b, &r, &t, 0);
                if (ok && !hop) puts("Invitation delivered over TCP");
                socket_close(fd);
            }
        }
        signal_stop();
        for (int f = 0; f < 2; f++) if (pending[f] >= 0) socket_close(pending[f]);
        for (int f = 0; f < 4; f++) if ((int)race[f].fd >= 0) socket_close(race[f].fd);
        if (!ok && sent) fprintf(stderr, "No completed direct admission over UDP or TCP\n");
        if (ok && hop) puts("Invitation delivered through a consenting member");
    }
    stun_reset();
    axis_wipe(&r, sizeof r);
    CHECK(attempted, "no usable address in invitation on this network");
    CHECK(opened, "no local route or socket for invitation candidates");
    CHECK(ok, "inviter unreachable or invitation no longer valid");
    uint8_t pin[32];
    axis_sha3(pin, b.p.admin, sizeof b.p.admin);
    CHECK(!memcmp(pin, t.admin, 32), "administrator mismatch");
    axis_wipe(&t, sizeof t);
    verify(&b);
    CHECK(!offline || (b.p.delegation.claimed &&
          !memcmp(b.p.delegation.grant.serial,v.serial,32) && !memcmp(b.p.nodes[b.p.count-1].auth.pk,k.auth.pk,AXIS_DSA_PK)),
          "invalid redemption receipt");
    axis_wipe(&v,sizeof v);
    char id[65];
    hex(id, app.id, 32);
    int me = 0;
    while (me < b.p.count && strcmp(id, b.p.nodes[me].key)) me++;
    CHECK(me < b.p.count && !memcmp(&b.p.nodes[me].auth, &k.auth, sizeof k.auth), "not admitted");
    pair_roster(&b.p, me);
    axis_wipe(&k, sizeof k);
    axis_wipe(psk, sizeof psk);
    persist(&b);
    printf("Joined as %s. No path verified yet.\n", b.p.nodes[me].ip);
}
