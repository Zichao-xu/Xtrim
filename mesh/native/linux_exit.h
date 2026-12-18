// iproute2 and resolvectl/resolvconf own the OS state. Undo only entries
// created by this process, while the tunnel interface still exists.
static char undo[SLOTS][256], dns_undo[128];
static int pins;
static void unpin(void) {
    while (pins)
        if (system(undo[--pins])) fprintf(stderr, "AXIS Mesh: check endpoint route\n");
}
static void pin(const char *via) {
    char cmd[256], line[512], gateway[16] = "", iface[IFNAMSIZ] = "";
    struct in_addr ip;
    CHECK(inet_pton(AF_INET, via, &ip) == 1, "invalid endpoint");
    snprintf(cmd, sizeof cmd, "ip -4 route get %s", via);
    FILE *f = popen(cmd, "r");
    CHECK(f && fgets(line, sizeof line, f) && !pclose(f), "cannot inspect endpoint route");
    char *dev = strstr(line, " dev "), *hop = strstr(line, " via ");
    CHECK(dev && sscanf(dev, " dev %15s", iface) == 1 && if_nametoindex(iface) &&
          strspn(iface, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == strlen(iface),
          "invalid uplink");
    if (!hop) return;
    CHECK(sscanf(hop, " via %15s", gateway) == 1 && inet_pton(AF_INET, gateway, &ip) == 1,
          "expected IPv4 gateway");
    snprintf(cmd, sizeof cmd, "ip -4 route show exact %s/32", via);
    f = popen(cmd, "r");
    CHECK(f, "cannot inspect host route");
    int exists = fgets(line, sizeof line, f) != NULL;
    CHECK(!pclose(f), "cannot inspect host route");
    if (exists) return;
    snprintf(cmd, sizeof cmd, "ip -4 route add %s/32 via %s dev %s", via, gateway, iface);
    CHECK(!system(cmd), "cannot reserve endpoint route");
    snprintf(undo[pins], sizeof undo[0], "ip -4 route del %s/32 via %s dev %s", via, gateway, iface);
    if (!pins++) atexit(unpin);
}
static void restore_dns(void) {
    if (system(dns_undo)) fprintf(stderr, "AXIS Mesh: check DNS configuration\n");
}
static void exit_dns(const char *address, const char *iface) {
    CHECK(probe_dns(address, iface, 1), "exit DNS unavailable; upgrade the gateway first");
    char cmd[256];
    if (!system("command -v resolvectl >/dev/null && resolvectl status >/dev/null 2>&1")) {
        snprintf(dns_undo, sizeof dns_undo, "resolvectl revert %s", iface);
        snprintf(cmd, sizeof cmd, "resolvectl dns %s %s && resolvectl domain %s '~.'", iface, address, iface);
    } else {
        CHECK(!system("command -v resolvconf >/dev/null"), "exit requires resolvectl or openresolv");
        snprintf(dns_undo, sizeof dns_undo, "resolvconf -d %s", iface);
        snprintf(cmd, sizeof cmd, "echo 'nameserver %s' | resolvconf -x -a %s", address, iface);
    }
    atexit(restore_dns);
    CHECK(!system(cmd), "cannot set tunnel DNS");
}
