// Keep SSH in the invoking user's context. Elevate only local enrollment.
#include "../mesh/native/home.h"
#ifdef _WIN32
#include "../mesh/native/win_net.h"
#define elevated(...) args(__VA_ARGS__)
#define missing(path, type) access(path, 0)
#else
#define elevated(...) (args("/usr/bin/sudo", __VA_ARGS__) + !geteuid())
#define missing(path, type) run(elevated("/bin/test", type, path))
#endif
static char bundle[4096], gateway[4096], network_file[4096];
static void gateway_paths(void) {
    const char *home = mesh_home();
    snprintf(bundle, sizeof bundle, "%s/linked", home);
    snprintf(gateway, sizeof gateway, "%s/gateway", home);
    snprintf(network_file, sizeof network_file, "%s/network", home);
}
static int save_input(char *file, char *data) {
    FILE *f = private_file(file);
    if (!f)
        return 1;
    int fail = fputs(data, f) < 0;
    return fclose(f) || fail;
}
static int link_gateway(char *dest) {
    if (!(isalnum((unsigned char)*dest) || *dest == '_') ||
        dest[strspn(dest, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.@-")])
        return bad();
    gateway_paths();
    char router[4096], client[4096], routes[4096];
#ifdef _WIN32
    char tmp[MAX_PATH], dir[MAX_PATH], ssh_path[MAX_PATH];
    unsigned nonce;
    if (!GetTempPathA(sizeof tmp, tmp) || random_bytes((unsigned char *)&nonce, sizeof nonce) ||
        snprintf(dir, sizeof dir, "%saxis-link-%08x", tmp, nonce) >= MAX_PATH ||
        !GetSystemDirectoryA(ssh_path, sizeof ssh_path - sizeof "/OpenSSH/ssh.exe")) return 1;
    strcat(ssh_path, "/OpenSSH/ssh.exe");
    if (!CreateDirectoryA(dir, NULL)) return 1;
#else
    char dir[] = "/tmp/axis-link.XXXXXX", *ssh_path = "/usr/bin/ssh";
    if (!mkdtemp(dir))
        return 1;
#endif
    snprintf(router, sizeof router, "%s/router", dir);
    snprintf(client, sizeof client, "%s/client", dir);
    snprintf(routes, sizeof routes, "%s/routes", dir);
    char *ssh[] = {ssh_path,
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
    if (child(elevated(mesh, "init", "10.203.77.2"), data, 256 * 1024, 0, -1) ||
        save_input(client, data))
        goto end;
    if (missing(bundle, "-d")) {
        if (!missing(network_file, "-e")) {
            error("existing membership found, use a fresh home");
            goto end;
        }
        if (run(elevated(mesh, "sign", bundle, client, router)))
            goto end;
    }
    if (run(elevated(mesh, "enroll", bundle)))
        goto end;
    char admin[4120], members[4120], replacement[4120];
    snprintf(admin, sizeof admin, "%s/admin.pub", bundle);
    snprintf(members, sizeof members, "%s/members.pq", bundle);
    snprintf(replacement, sizeof replacement, "%s.new", gateway);
    ssh[9] = "axis gateway enable";
#ifdef _WIN32
    FILE *stream = tmpfile();
    if (!stream) goto end;
    int failed = 0;
    for (int i = 0; i < 2 && !failed; i++) {
        FILE *in = fopen(i ? members : admin, "rb");
        if (!in) { failed = 1; break; }
        size_t bytes;
        while ((bytes = fread(data, 1, 256 * 1024, in)))
            if (fwrite(data, 1, bytes, stream) != bytes) { failed = 1; break; }
        failed |= ferror(in);
        fclose(in);
    }
    failed = failed || fseek(stream, 0, SEEK_SET) || child(ssh, data, 256 * 1024, 0, fileno(stream));
    fclose(stream);
    if (failed || save_input(replacement, data) ||
        !MoveFileExA(replacement, gateway, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) goto end;
#else
    int pipefd[2];
    if (pipe(pipefd))
        goto end;
    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        if (dup2(pipefd[1], 1) < 0)
            _exit(126);
        close(pipefd[1]);
        _exit(foreground(elevated("/bin/cat", admin, members)));
    }
    close(pipefd[1]);
    if (pid < 0) {
        close(pipefd[0]);
        goto end;
    }
    int status, failed = child(ssh, data, 256 * 1024, 0, pipefd[0]);
    close(pipefd[0]);
    if (waitpid(pid, &status, 0) != pid || status || failed || save_input(routes, data))
        goto end;
    int fd = open(routes, O_RDONLY);
    if (fd < 0)
        goto end;
    failed = child(elevated("/usr/bin/tee", replacement), data, 256 * 1024, 0, fd);
    close(fd);
    if (failed || run(elevated("/bin/mv", replacement, gateway)))
        goto end;
#endif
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
    gateway_paths();
    char *cmd[9] = {mesh, "connect", NULL};
    int k = 2;
    if (n == 2)
        cmd[k++] = v[1];
    FILE *f = fopen(network_file, "rb");
    if (f) {
        char h[8];
        int direct = fread(h, 1, 8, f) == 8 && !memcmp(h, "AXISPQ5", 8);
        fclose(f);
        if (direct)
            return mesh_foreground(cmd);
    }
    char *data = load_text(gateway);
    if (!data)
        return errno == ENOENT ? mesh_foreground(cmd) : error("cannot read gateway");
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
    return mesh_foreground(cmd);
}
