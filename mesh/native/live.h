// Mesh opt-in, local administrator only. Mesh owns OS routes (Table=off).
// Each request names one peer. An existing peer retains its keys and paths
// on prefix replacement. A removed peer loses all key slots.
#pragma once
#ifndef _WIN32
#include <sysexits.h>

#define stop_live() (g_stop = 1)
#else
#define stop_live() SetEvent(g_stop)
#endif
typedef struct {
    axis_device *dev;
    int *npeers;
    char **aips;
    axis_aip *aip;
    km *driver;
    uint64_t *ptx, *prx;
#ifndef _WIN32
    tun_ctx *tun;
#endif
} Live;

static int live_table(Live *c, int index, const char *replacement, axis_aip *next) {
    for (int i = 0; i < TUN_PEERS; i++) {
        const char *text = i == index ? replacement : c->aips[i];
        if (!text) continue;
        char buf[512], *save;
        if (!*text || strlen(text) >= sizeof buf) return EINVAL;
        strcpy(buf, text);
        int n = 0;
        for (char *s = strtok_r(buf, ", ", &save); s; s = strtok_r(NULL, ", ", &save)) {
            size_t prev = next->n;
            if (++n > 16 || strlen(s) >= 64 || !strchr(s, '/') ||
                axis_aip_add(next, s, &c->dev->peers[i]) || prev == next->n) return EINVAL;
        }
        if (!n) return EINVAL;
    }
    // Install the exit last. Only exact member hosts may override it.
    // The table becomes immutable until tunnel teardown.
    int exit = replacement && !strcmp(replacement, "0.0.0.0/1,128.0.0.0/1");
    // Never let a withdrawal expose a more specific route to another owner.
    for (size_t i = 0; i < next->n; i++) {
        axis_aip_entry *a = &next->e[i];
        if (!a->bits) return EINVAL;
        for (size_t j = i + 1; j < next->n; j++) {
            axis_aip_entry *b = &next->e[j]; // sorted longest first
            if (exit && !a->v6 && !b->v6 && a->bits == 32 && b->bits == 1 &&
                b->peer == &c->dev->peers[index]) continue;
            if (prefix_overlap(a, b)) return EEXIST;
        }
    }
    return 0;
}

static int live_edit(Live *c, const uint8_t pub[32], axis_endpoint *ep, char *text, const uint8_t *psk) {
    for (int i = 0; i < *c->npeers; i++)
        if (c->aips[i] && !strcmp(c->aips[i], "0.0.0.0/1,128.0.0.0/1")) return EBUSY;
    int i, added = 0, err = EINVAL;
    axis_aip next = {0};
    char *copy = text ? strdup(text) : NULL;
    if (text && !copy) return ENOMEM;
    for (i = 0; i < *c->npeers; i++)
        if (c->aips[i] && !memcmp(c->dev->peers[i].hs.pub, pub, 32)) break;
    if (i == *c->npeers) {
        if (!text) return ENOENT;
        axis_dpeer *p = axis_device_add_peer(c->dev, pub, psk, ep);
        if (!p) goto done;
        i = (int)(p - c->dev->peers);
        added = 1;
    } else if (ep) goto done; // never replace authenticated paths via a prefix edit
    if (c->driver && i >= AXIS_KIF_PEERS) { err = ENOSPC; goto done; }
    err = live_table(c, i, text, &next);
    if (err) goto done;
    if (!added && text && !axis_device_configure(c->dev, pub, psk, NULL, 1)) {
        err = EINVAL;
        goto done;
    }
    if (!text) {
        // All reference jobs drained before taking smu. No key can be held.
        if (axis_device_remove_peer(c->dev, i)) { stop_live(); err = EBUSY; goto done; }
#ifndef _WIN32
        free((void *)c->tun->host[i]);
        c->tun->host[i] = NULL;
        c->tun->switches[i] = c->tun->resolved_ns[i] = 0;
#endif
        c->ptx[i] = c->prx[i] = 0;
    }
    axis_aip_free(c->aip);
    *c->aip = next;
    free(c->aips[i]);
    c->aips[i] = copy;
    *c->npeers = (int)c->dev->npeers;
    km *k = c->driver;
    if (k) {
        k->npeers = *c->npeers;
        // Publish routes now. The existing no-key counter triggers a handshake
        // on demand, after discovery or the relay has established a path.
        if (!added) memset(&k->ep[i], 0, sizeof k->ep[i]);
        km_sync(k, i, now_ns());
        if (!text) {
            // Retire keys and prefixes synchronously before a slot can be reused.
            axis_kif_peer empty = { .peer = (uint32_t)i };
            if (k->cmd(k, AXIS_KIF_SET_PEER, &empty, sizeof empty, NULL, 0)) k->failed = 1;
        }
        if (k->failed) return EIO;
    }
    return 0;
done:
    if (added) axis_device_remove_peer(c->dev, i);
    axis_aip_free(&next);
    free(copy);
    return err;
}

// The Mesh passes its userspace reason by name (AXIS_MESH_USER). An unknown name is an error.
static int leave_kernel_named(conf *cf, const char *name) {
    for (int i = 0; i < USER_NREASONS; i++)
        if (!strcmp(name, user_reason_name[i])) return leave_kernel(cf, i), 0;
    fprintf(stderr, "AXIS Mesh: unknown userspace reason %s\n", name);
    return -1;
}
#ifndef _WIN32
// Only the root-owned Mesh process issues peer operations. The UAPI
// loop buffers the complete, bounded request before taking any locks.
static int live_request(tun_ctx *c, int fd, char *line) {
#ifdef __APPLE__
    uid_t uid;
    gid_t gid;
    if (getpeereid(fd, &uid, &gid) || uid) return EPERM;
#else
    struct ucred cred;
    socklen_t len = sizeof cred;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) || cred.uid) return EPERM;
#endif
    char *host, *text;
    uint8_t pub[32];
    if (!(host = strchr(line, ' ')) || host - line != 64 || parse_hex(line, pub, 32)) return EINVAL;
    if (!(text = strchr(++host, ' '))) return EINVAL;
    *text++ = 0;
    if (!*text || strlen(text) >= 512 || strpbrk(text, " \t\r") || *text == ',' ||
        text[strlen(text)-1] == ',' || strstr(text, ",,")) return EINVAL;
    axis_endpoint ep, *endpoint = NULL;
    if (strcmp(host, "-")) {
        struct sockaddr_in6 sa = {.sin6_family = AF_INET6};
        char *port = strchr(host, ':');
        if (!port) return EINVAL;
        *port++ = 0;
        if (!*port || strlen(port) > 5 || strspn(port, "0123456789") != strlen(port) ||
            !atoi(port) || atoi(port) > 65535 ||
            inet_pton(AF_INET, host, &sa.sin6_addr.s6_addr[12]) != 1) return EINVAL;
        sa.sin6_addr.s6_addr[10] = sa.sin6_addr.s6_addr[11] = 255;
        sa.sin6_port = htons(atoi(port));
        ep_of(&ep, &sa);
        endpoint = &ep;
    }
    uint8_t secret[32] = {0}, *psk = NULL;
    // Mesh always adds a fresh peer with a provisioned, nonzero key.
    // Removal is the only operation permitted without one.
    if (strcmp(text, "-")) {
        char *field = strchr(text, ':');
        if (!field || strlen(field + 1) != 64) return EINVAL;
        *field++ = 0;
        int bad = parse_hex(field, secret, sizeof secret);
        axis_wipe(field, 64);
        if (bad || !axis_ct_compare(secret, (uint8_t[32]){0}, 32)) {
            axis_wipe(secret, sizeof secret);
            return EINVAL;
        }
        psk = secret;
    }
    pthread_rwlock_wrlock(&c->membership);
    pthread_mutex_lock(&c->smu);
    Live live = {&c->dev, &c->npeers, c->aips, &c->aip, c->driver, c->ptx, c->prx, c};
    int err = live_edit(&live, pub, endpoint, strcmp(text, "-") ? text : NULL, psk);
    axis_wipe(secret, sizeof secret);
    pthread_mutex_unlock(&c->smu);
    pthread_rwlock_unlock(&c->membership);
    return err;
}

// The private engine receives a node seed and an IPv4 host over its
// inherited pipe. No configuration parser or raw-key flags are exposed.
#ifdef __APPLE__
// Darwin has no PR_SET_PDEATHSIG. Close the utun even after a supervisor crash.
static void *watch_parent(void *unused) {
    while (getppid() != 1)
        sleep(1);
    _exit(1);
}
#endif
static int live_init(conf *cf) {
    char key[65], ip[16];
    struct in_addr v4;
    if (scanf("%64[0-9a-fA-F] %15[0-9.]", key, ip) != 2 || strlen(key) != 64 ||
        parse_hex(key, cf->priv, 32) || inet_pton(AF_INET, ip, &v4) != 1) return -1;
    axis_wipe(key, sizeof key);
    cf->table_off = cf->dup = cf->naddr = 1;
    cf->kernel = PATH_AUTO;
    const char *user = getenv("AXIS_MESH_USER"); // a reason from conf.h, set by the Mesh
    if (user && leave_kernel_named(cf, user)) return -1;
    cf->port = 42100;
#ifdef __APPLE__
    if (getenv("AXIS_OUTBOUND")) {
        // KIF needs a nonzero port. Ask the OS for an ephemeral source port
        // so an outbound session can coexist with a listening gateway.
        struct sockaddr_in a = { .sin_family = AF_INET };
        socklen_t n = sizeof a;
        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0 || bind(fd, (struct sockaddr *)&a, n) || getsockname(fd, (struct sockaddr *)&a, &n))
            return -1;
        close(fd);
        cf->port = ntohs(a.sin_port);
    }
    pthread_t watcher;
    if (pthread_create(&watcher, NULL, watch_parent, NULL)) return -1;
    pthread_detach(watcher);
#endif
    snprintf(cf->addr[0], sizeof cf->addr[0], "%s/32", ip);
    return 0;
}
#endif
