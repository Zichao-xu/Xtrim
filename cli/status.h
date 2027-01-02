// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#ifndef TUNNELS
#define TUNNELS "/var/run/axis"
#endif
// A snapshot owns its reply buffers. Field pointers expire on refresh.
typedef unsigned long long Count;
typedef struct {
    char *endpoint, *state;
    Count rtt;
} Path;
typedef struct {
    char *key, *endpoint, **allowed;
    int na, np;
    Path *paths;
    Count rx, tx, proto, keep, stamp;
} Peer;
typedef struct {
    char *name, *raw, *err, **addresses;
    int na, np;
    Peer *peers;
    Count port;
#ifdef _WIN32
    ULONG owner;
#endif
} Tunnel;
typedef struct {
    Tunnel *items;
    int n;
} Snapshot;
#define append(array, n)                                                                                   \
    ((array) = resize((array), ((n) + 1) * sizeof *(array)), memset(&(array)[(n)++], 0, sizeof *(array)))
static void clear_peers(Tunnel *t) {
    for (int i = 0; i < t->np; i++) {
        free(t->peers[i].allowed);
        free(t->peers[i].paths);
    }
    free(t->peers);
    t->peers = NULL;
    t->np = 0;
    t->port = 0;
}
static void release_snapshot(Snapshot *s) {
    for (int i = 0; i < s->n; i++) {
        Tunnel *t = s->items + i;
        clear_peers(t);
        for (int j = 0; j < t->na; j++)
            free(t->addresses[j]);
        free(t->addresses);
        free(t->raw);
        free(t->name);
    }
    free(s->items);
    *s = (Snapshot){0};
}
static int parse(Tunnel *t) {
    int port = 0, local = 0, version = 0;
    Peer *p = NULL;
    Path *path = NULL;
    char *next;
    for (char *l = t->raw; l && *l; l = next) {
        next = strchr(l, '\n');
        if (!next)
            return 0;
        *next++ = 0;
        char *v = strchr(l, '=');
        if (!v)
            return 0;
        *v++ = 0;
        for (char *q = v; *q; q++)
            if (*q < 32 || *q > 126)
                return 0;
        if (eq(l, "errno"))
            return port && eq(v, "0") && eq(next, "\n");
        if (eq(l, "listen_port")) {
            if (port++ || !numeric(v, 65535))
                return 0;
            t->port = atoi(v);
            continue;
        }
        if (!port)
            return 0;
        if (eq(l, "local_public_key") || eq(l, "public_key")) {
            if (strlen(v) != 64 || !hexstr(v))
                return 0;
            if (*l == 'l') {
                if (p || local++)
                    return 0;
                continue;
            }
            for (int i = 0; i < t->np; i++)
                if (eq(t->peers[i].key, v))
                    return 0;
            p = append(t->peers, t->np);
            version = 0;
            p->key = v;
            p->endpoint = "";
            path = NULL;
            continue;
        }
        if (!p)
            return 0;
        if (eq(l, "endpoint"))
            p->endpoint = v;
        else if (eq(l, "allowed_ip")) {
            append(p->allowed, p->na);
            p->allowed[p->na - 1] = v;
        } else if (eq(l, "path_endpoint")) {
            path = append(p->paths, p->np);
            path->endpoint = v;
            path->state = "";
        } else if (eq(l, "path_state")) {
            if (!path)
                return 0;
            path->state = v;
        } else {
            Count *dest = NULL;
            if (eq(l, "path_rtt_usec")) {
                if (!path)
                    return 0;
                dest = &path->rtt;
            }
            if (eq(l, "rx_bytes"))
                dest = &p->rx;
            if (eq(l, "tx_bytes"))
                dest = &p->tx;
            if (eq(l, "protocol_version")) {
                if (version++)
                    return 0;
                dest = &p->proto;
            }
            if (eq(l, "persistent_keepalive_interval"))
                dest = &p->keep;
            if (eq(l, "last_handshake_time_sec"))
                dest = &p->stamp;
            if (dest) {
                errno = 0;
                if (!*v || v[strspn(v, "0123456789")])
                    return 0;
                *dest = strtoull(v, NULL, 10);
                if (errno)
                    return 0;
            }
        }
    }
    return 0;
}
enum { REPLY_LIMIT = 128 * 1024 };
// Returns -1 for the socket of an engine that is gone. A refusal alone does not prove that: a busy
// engine refuses too, but it still has its interface.
static int query(Tunnel *t) {
    t->raw = resize(NULL, REPLY_LIMIT + 1);
    size_t used = 0;
#ifdef _WIN32
    char path[512];
    if (snprintf(path, sizeof path, "\\\\.\\pipe\\axis\\%s", t->name) >= (int)sizeof path)
        return 0;
    WaitNamedPipeA(path, 2000);
    HANDLE fd = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    if (fd == INVALID_HANDLE_VALUE)
        return 0;
    GetNamedPipeServerProcessId(fd, &t->owner);
    DWORD written, mode = PIPE_NOWAIT;
    if (!SetNamedPipeHandleState(fd, &mode, NULL, NULL) || !WriteFile(fd, "get=1\n\n", 7, &written, NULL) ||
        written != 7) {
        CloseHandle(fd);
        return 0;
    }
    ULONGLONG deadline = GetTickCount64() + 2000;
#else
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    if (snprintf(a.sun_path, sizeof a.sun_path, TUNNELS "/%s.sock", t->name) >= (int)sizeof a.sun_path)
        return 0;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return 0;
    struct timeval tv = {2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    int refused = connect(fd, (void *)&a, sizeof a) ? errno : 0;
    if (refused || write(fd, "get=1\n\n", 7) != 7) {
        close(fd);
        return refused == ECONNREFUSED && !if_nametoindex(t->name) ? -1 : 0;
    }
#endif
    while (used < REPLY_LIMIT) {
#ifdef _WIN32
        DWORD got = 0;
        if (GetTickCount64() >= deadline)
            break;
        if (!ReadFile(fd, t->raw + used, REPLY_LIMIT - used, &got, NULL)) {
            if (GetLastError() == ERROR_NO_DATA) {
                Sleep(10);
                continue;
            }
            break;
        }
#else
        int got = read(fd, t->raw + used, REPLY_LIMIT - used);
#endif
        if (got <= 0)
            break;
        used += got;
        if (used >= 2 && !memcmp(t->raw + used - 2, "\n\n", 2))
            break;
    }
#ifdef _WIN32
    CloseHandle(fd);
#else
    close(fd);
#endif
    t->raw[used] = 0;
    return used && !memchr(t->raw, 0, used) && parse(t);
}
static void add_name(Snapshot *s, char *n) {
    if (!name_ok(n))
        return;
    Tunnel *t = append(s->items, s->n);
    t->name = copy(n);
}
static int discover(Snapshot *s) {
#ifdef _WIN32
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    if (!scm)
        return 1;
    DWORD need = 0, count = 0, resume = 0;
    int more;
    do {
        DWORD cap = 256 * 1024;
        ENUM_SERVICE_STATUS_PROCESSA *rows = resize(NULL, cap);
        BOOL ok = EnumServicesStatusExA(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                                        (BYTE *)rows, cap, &need, &count, &resume, NULL);
        more = !ok && GetLastError() == ERROR_MORE_DATA;
        if (ok || more)
            for (DWORD i = 0; i < count; i++) {
                char *n = rows[i].lpServiceName;
                if (!strncmp(n, "AxisTunnel$", 11))
                    add_name(s, n + 11);
            }
        free(rows);
        if (!ok && !more) {
            CloseServiceHandle(scm);
            return 1;
        }
    } while (more);
    CloseServiceHandle(scm);
    for (int i = 0; i < s->n; i++)
        if (!strcasecmp(s->items[i].name, "axis0")) return 0;
    if (WaitNamedPipeA("\\\\.\\pipe\\axis\\axis0", 1) || GetLastError() == ERROR_SEM_TIMEOUT)
        add_name(s, "axis0");
#else
    DIR *d = opendir(TUNNELS);
    if (!d)
        return errno != ENOENT;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(d);
        if (!e) {
            int failed = errno != 0;
            closedir(d);
            return failed;
        }
        char *n = e->d_name;
        char *ext = strrchr(n, '.');
        if (ext && eq(ext, ".sock")) {
            *ext = 0;
            add_name(s, n);
        }
    }
#endif
    return 0;
}
static void add_address(Tunnel *t, struct sockaddr *a, int bits) {
    if (!a || (a->sa_family != AF_INET && a->sa_family != AF_INET6))
        return;
    char ip[INET6_ADDRSTRLEN + 8];
    void *src = a->sa_family == AF_INET ? (void *)&((struct sockaddr_in *)a)->sin_addr
                                        : (void *)&((struct sockaddr_in6 *)a)->sin6_addr;
    if (!inet_ntop(a->sa_family, src, ip, sizeof ip))
        return;
    snprintf(ip + strlen(ip), sizeof ip - strlen(ip), "/%d", bits);
    append(t->addresses, t->na);
    t->addresses[t->na - 1] = copy(ip);
}
static void addresses(Tunnel *t) {
#ifdef _WIN32
    WCHAR label[128];
    swprintf(label, 128, L"AXIS %lu", t->owner);
    ULONG size = 0;
    if (GetAdaptersAddresses(AF_UNSPEC, 0, NULL, NULL, &size) != ERROR_BUFFER_OVERFLOW)
        return;
    IP_ADAPTER_ADDRESSES *first = resize(NULL, size);
    if (!GetAdaptersAddresses(AF_UNSPEC, 0, NULL, first, &size)) {
        int user = 0;
        for (IP_ADAPTER_ADDRESSES *a = first; a; a = a->Next)
            if (a->FriendlyName && !wcscmp(a->FriendlyName, label)) user = 1;
        for (IP_ADAPTER_ADDRESSES *a = first; a; a = a->Next)
            if (user ? a->FriendlyName && !wcscmp(a->FriendlyName, label)
                     : a->Description && !wcscmp(a->Description, L"AXIS Tunnel"))
                for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next)
                    add_address(t, u->Address.lpSockaddr, u->OnLinkPrefixLength);
    }
    free(first);
#else
    struct ifaddrs *first;
    if (getifaddrs(&first))
        return;
    for (struct ifaddrs *a = first; a; a = a->ifa_next) {
        if (!eq(a->ifa_name, t->name) || !a->ifa_netmask || !a->ifa_addr)
            continue;
        int v4 = a->ifa_addr->sa_family == AF_INET;
        if (!v4 && a->ifa_addr->sa_family != AF_INET6)
            continue;
        unsigned char *m = v4 ? (void *)&((struct sockaddr_in *)a->ifa_netmask)->sin_addr
                              : (void *)&((struct sockaddr_in6 *)a->ifa_netmask)->sin6_addr;
        int bits = 0;
        for (int i = 0; i < (v4 ? 4 : 16); i++)
            bits += __builtin_popcount(m[i]);
        add_address(t, a->ifa_addr, bits);
    }
    freeifaddrs(first);
#endif
}
static int by_name(const void *a, const void *b) {
    return strcmp(((Tunnel *)a)->name, ((Tunnel *)b)->name);
}
static int snapshot(Snapshot *s, char *name) {
    if (*name)
        add_name(s, name);
    else if (discover(s)) {
        release_snapshot(s);
        return error("cannot list interfaces, check permissions");
    }
    if (s->n > 1)
        qsort(s->items, s->n, sizeof(Tunnel), by_name);
    for (int i = 0; i < s->n; i++) {
        Tunnel *t = s->items + i;
        int answer = query(t);
        if (answer < 0 && !*name) {
            free(t->raw);
            free(t->name);
            s->n--;
            memmove(t, t + 1, (s->n - i) * sizeof *t);
            i--;
        } else if (answer <= 0) {
            clear_peers(t);
            t->err = "status unavailable or invalid, check permissions and service";
        } else
            addresses(t);
    }
    return 0;
}
static void strings(char **a, int n, int json) {
    if (json)
        putchar('[');
    for (int i = 0; i < n; i++) {
        if (i)
            printf(", ");
        if (json)
            quote(a[i]);
        else
            printf("%s", a[i]);
    }
    if (json)
        putchar(']');
    else if (!n)
        printf("-");
}
static void json_peer(Peer *p) {
    printf("{\"public_key\":\"%s\",\"protocol_version\":%llu,\"endpoint\":", p->key, p->proto);
    quote(p->endpoint);
    printf(",\"allowed_ips\":");
    strings(p->allowed, p->na, 1);
    printf(",\"last_handshake_time_sec\":%llu,\"persistent_keepalive_interval\":%llu,\"rx_bytes\":%llu,"
           "\"tx_bytes\":%llu,\"paths\":[",
           p->stamp, p->keep, p->rx, p->tx);
    for (int i = 0; i < p->np; i++) {
        Path *a = p->paths + i;
        printf("%s{\"endpoint\":", i ? "," : "");
        quote(a->endpoint);
        printf(",\"state\":");
        quote(a->state);
        printf(",\"rtt_usec\":%llu}", a->rtt);
    }
    printf("]}");
}
// The CLI and the control service publish the same snapshot. An unreadable
// tunnel keeps its own error and does not hide the other interfaces.
static int json_tunnels(const Snapshot *s, const char *key) {
    int failed = 0;
    putchar('[');
    for (int i = 0; i < s->n; i++) {
        Tunnel *t = s->items + i;
        printf("%s{\"interface\":\"%s\",\"listen_port\":%llu,\"addresses\":", i ? "," : "", t->name, t->port);
        strings(t->addresses, t->na, 1);
        printf(",\"peers\":[");
        int written = 0;
        for (int j = 0; j < t->np; j++) {
            Peer *p = t->peers + j;
            if (key && strncmp(p->key, key, strlen(key)))
                continue;
            if (written++)
                putchar(',');
            json_peer(p);
        }
        putchar(']');
        if (t->err) {
            failed = 1;
            printf(",\"error\":");
            quote(t->err);
        }
        putchar('}');
    }
    puts("]");
    return failed;
}
static int route_check(char *name, char *ep) {
    char host[256], service[6], ip[INET6_ADDRSTRLEN];
    struct addrinfo hints = {.ai_socktype = SOCK_DGRAM, .ai_flags = AI_NUMERICHOST | AI_NUMERICSERV}, *ai;
    if (!endpoint(ep, host, service) || getaddrinfo(host, service, &hints, &ai))
        return 1;
#ifdef _WIN32
    SOCKET fd = socket(ai->ai_family, SOCK_DGRAM, 0);
#else
    int fd = socket(ai->ai_family, SOCK_DGRAM, 0);
#endif
    struct sockaddr_storage local;
    socklen_t sl = sizeof local;
    int fail = connect(fd, ai->ai_addr, ai->ai_addrlen) || getsockname(fd, (void *)&local, &sl) ||
               getnameinfo((void *)&local, sl, ip, sizeof ip, NULL, 0, NI_NUMERICHOST);
#ifdef _WIN32
    closesocket(fd);
#else
    close(fd);
#endif
    freeaddrinfo(ai);
    printf("%s %s %s %s\n", name, ep, fail ? "no local UDP route" : "local UDP source", fail ? "" : ip);
    return fail;
}
static char *age(Peer *p, char buf[48]) {
    if (!p->stamp)
        return "none";
    Count now = time(NULL);
    snprintf(buf, 48, "%llus ago", now > p->stamp ? now - p->stamp : 0);
    return buf;
}
static char *label(Peer *p) { return p->na ? p->allowed[0] : p->key; }
static int report(char *cmd, char *name, char *key, int json) {
    do {
        Snapshot s = {0};
        if (snapshot(&s, name))
            return 1;
        int matches = 0, failed = 0, checked = 0;
        if (key) {
            for (int i = 0; i < s.n; i++)
                for (int j = 0; j < s.items[i].np; j++)
                    if (!strncmp(s.items[i].peers[j].key, key, strlen(key)))
                        matches++;
            if (matches != 1) {
                release_snapshot(&s);
                return error("specify a unique peer prefix and interface");
            }
        }
        failed = !s.n && eq(cmd, "doctor");
        if (json) {
            failed |= json_tunnels(&s, key);
            release_snapshot(&s);
            return failed;
        }
        if (!s.n)
            puts("No running tunnels found. Start one with xtrim up -f FILE.");
        for (int i = 0; i < s.n; i++) {
            Tunnel *t = s.items + i;
            if (t->err) {
                failed = 1;
                printf("%s %s\n", t->name, t->err);
                continue;
            } else if (!eq(cmd, "netcheck")) {
                printf("%s  ", t->name);
                strings(t->addresses, t->na, 0);
                if (eq(cmd, "ip")) {
                    puts("");
                    continue;
                }
                printf("  UDP %llu  %d peers\n", t->port, t->np);
                if (eq(cmd, "doctor")) {
                    puts("  Local status reachable. Handshake age does not prove reachability.");
                    if (!t->na)
                        puts("  No local address reported.");
                    if (!t->np)
                        puts("  No peers configured.");
                }
            }
            for (int j = 0; j < t->np; j++) {
                Peer *p = t->peers + j;
                if (key && strncmp(p->key, key, strlen(key)))
                    continue;
                if (eq(cmd, "netcheck")) {
                    for (int k = -1; k < p->np; k++) {
                        char *ep = k < 0 ? p->endpoint : p->paths[k].endpoint;
                        if (!*ep || (k >= 0 && eq(ep, p->endpoint)))
                            continue;
                        checked++;
                        failed |= route_check(t->name, ep);
                    }
                    continue;
                }
                char buf[48];
                printf("  %-20.44s %.12s  handshake %s  RX %llu B  TX %llu B\n", label(p), p->key,
                       age(p, buf), p->rx, p->tx);
                if (eq(cmd, "show")) {
                    printf("    Public key  %s\n    Protocol v%llu  Keepalive %llus\n    Endpoint %s\n    "
                           "Allowed ",
                           p->key, p->proto, p->keep, p->endpoint);
                    strings(p->allowed, p->na, 0);
                    puts("");
                }
                if (eq(cmd, "doctor")) {
                    if (!p->na)
                        puts("    No allowed IPs. Check peer routes.");
                    if (!p->stamp)
                        puts(*p->endpoint ? "    No current session. Try xtrim ping."
                                          : "    Waiting for incoming handshake.");
                }
                if (!eq(cmd, "status") && !eq(cmd, "watch")) {
                    if (!p->np)
                        puts("    No path samples");
                    for (int k = 0; k < p->np; k++)
                        printf("    %s  %.2f ms  %s\n", p->paths[k].state, p->paths[k].rtt / 1000.,
                               p->paths[k].endpoint);
                }
            }
        }
        fflush(stdout);
        release_snapshot(&s);
        if (eq(cmd, "netcheck") && !checked)
            return error("no known endpoints to check");
        if (!eq(cmd, "watch"))
            return failed;
        sleep(1);
    } while (1);
}
