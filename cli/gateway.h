// Keep SSH in the invoking user's context. Elevate only local enrollment.
#include <arpa/inet.h>
#define HOME_DIR "/var/lib/axis-mesh-pq"
#define BUNDLE HOME_DIR "/linked"
#define GATEWAY HOME_DIR "/gateway"
static int save_input(char *file, char *data) {
    FILE *f = fopen(file, "wbx");
    if (!f)
        return 1;
    int fail = fputs(data, f) < 0;
    return fclose(f) || fail;
}
static int link_gateway(char *dest) {
    if (!(isalnum((unsigned char)*dest) || *dest == '_') ||
        dest[strspn(dest, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.@-")])
        return bad();
    char dir[] = "/tmp/axis-link.XXXXXX", router[128], client[128], routes[128];
    if (!mkdtemp(dir))
        return 1;
    snprintf(router, sizeof router, "%s/router", dir);
    snprintf(client, sizeof client, "%s/client", dir);
    snprintf(routes, sizeof routes, "%s/routes", dir);
    char *ssh[] = {"/usr/bin/ssh",
                   "-T",
                   "-o",
                   "StrictHostKeyChecking=yes",
                   "-o",
                   "ForwardAgent=no",
                   "-o",
                   "ClearAllForwardings=yes",
                   dest,
                   "axis gateway card",
                   NULL};
    char *data = resize(NULL, 256 * 1024);
    int rc = 1;
    puts("Linking a trusted OpenWrt gateway. This enables boot, UDP 42100 and LAN/WAN forwarding.");
    if (child(ssh, data, 256 * 1024, 0, -1) || save_input(router, data))
        goto end;
    if (child(args("/usr/bin/sudo", mesh, "init", "10.203.77.2"), data, 256 * 1024, 0, -1) ||
        save_input(client, data))
        goto end;
    if (run(args("/usr/bin/sudo", "/bin/test", "-d", BUNDLE))) {
        if (!run(args("/usr/bin/sudo", "/bin/test", "-e", HOME_DIR "/network"))) {
            error("existing membership found, use a fresh home");
            goto end;
        }
        if (run(args("/usr/bin/sudo", mesh, "sign", BUNDLE, client, router)))
            goto end;
    }
    if (run(args("/usr/bin/sudo", mesh, "enroll", BUNDLE)))
        goto end;
    int pipefd[2];
    if (pipe(pipefd))
        goto end;
    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        if (dup2(pipefd[1], 1) < 0)
            _exit(126);
        close(pipefd[1]);
        _exit(foreground(args("/usr/bin/sudo", "/bin/cat", BUNDLE "/admin.pub", BUNDLE "/members.pq")));
    }
    close(pipefd[1]);
    if (pid < 0) {
        close(pipefd[0]);
        goto end;
    }
    ssh[9] = "axis gateway enable";
    int status, failed = child(ssh, data, 256 * 1024, 0, pipefd[0]);
    close(pipefd[0]);
    if (waitpid(pid, &status, 0) != pid || status || failed || save_input(routes, data))
        goto end;
    int fd = open(routes, O_RDONLY);
    if (fd < 0)
        goto end;
    failed = child(args("/usr/bin/sudo", "/usr/bin/tee", GATEWAY ".new"), data, 256 * 1024, 0, fd);
    close(fd);
    if (failed || run(args("/usr/bin/sudo", "/bin/mv", GATEWAY ".new", GATEWAY)))
        goto end;
    puts("Linked. Run axis connect or axis connect --exit-v4. IPv6 stays local.");
    rc = 0;
end:
    unlink(router);
    unlink(client);
    unlink(routes);
    rmdir(dir);
    free(data);
    return rc;
}
static int linked(int n, char **v) {
    char *cmd[9] = {mesh, "connect", NULL};
    int k = 2;
    if (n == 2)
        cmd[k++] = v[1];
    FILE *f = fopen(HOME_DIR "/network", "rb");
    if (f) {
        char h[8];
        int direct = fread(h, 1, 8, f) == 8 && !memcmp(h, "AXISPQ5", 8);
        fclose(f);
        if (direct)
            return foreground(cmd);
    }
    char *data = load_text(GATEWAY);
    if (!data)
        return errno == ENOENT ? foreground(cmd) : error("cannot read gateway");
    char local[16], bits[4], wan[16], extra, subnet[24];
    struct in_addr ip;
    int fields = sscanf(data, "%15s %3s %15s %c", local, bits, wan, &extra);
    if ((fields != 2 && fields != 3) || inet_pton(AF_INET, local, &ip) != 1 || !numeric(bits, 32))
        return bad();
    uint32_t addr = ntohl(ip.s_addr);
    if (addr >> 24 != 10 && addr >> 20 != 0xac1 && addr >> 16 != 0xc0a8)
        return bad();
    uint32_t mask = atoi(bits) ? UINT32_MAX << (32 - atoi(bits)) : 0;
    struct ifaddrs *first;
    if (getifaddrs(&first))
        return 1;
    int onlan = 0;
    for (struct ifaddrs *a = first; a; a = a->ifa_next) {
        if (!a->ifa_addr || !a->ifa_netmask || a->ifa_addr->sa_family != AF_INET)
            continue;
        uint32_t diff = ntohl(((struct sockaddr_in *)a->ifa_addr)->sin_addr.s_addr) ^ addr;
        if (!(diff & (mask | ntohl(((struct sockaddr_in *)a->ifa_netmask)->sin_addr.s_addr))))
            onlan = 1;
    }
    freeifaddrs(first);
    cmd[k++] = "--via";
    if (onlan)
        cmd[k++] = local;
    else {
        if (fields != 3 || inet_pton(AF_INET, wan, &ip) != 1)
            return error("missing WAN address, specify --via IPv4");
        ip.s_addr = htonl(addr & mask);
        snprintf(subnet, sizeof subnet, "%s/%d", inet_ntoa(ip), atoi(bits));
        cmd[k++] = wan;
        cmd[k++] = "--subnet";
        cmd[k++] = subnet;
    }
    return foreground(cmd);
}
