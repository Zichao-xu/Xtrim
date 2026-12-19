// rtnetlink (core/tools/rtnl.h) and resolvectl/resolvconf own the OS state. Undo only entries
// created by this process, while the tunnel interface still exists.
#include "../../core/tools/rtnl.h"
static struct { unsigned ifi; char via[INET_ADDRSTRLEN]; unsigned char gw[4]; } undo[SLOTS];
static char dns_undo[128];
static int pins;
static void unpin(void) {
    for (; pins; pins--)
        if (rt_set(RTM_DELROUTE, undo[pins - 1].ifi, undo[pins - 1].via, undo[pins - 1].gw)) fprintf(stderr, "AXIS Mesh: check endpoint route\n");
}
// keep the endpoint on the current uplink: a host route through its gateway
static void pin(const char *via) {
    nl_msg m, r;
    struct in_addr ip;
    struct rtmsg h = {.rtm_family = AF_INET, .rtm_dst_len = 32};
    int n = 0;
    CHECK(inet_pton(AF_INET, via, &ip) == 1, "invalid endpoint");
    rt_init(&m, RTM_GETROUTE, 0, &h, sizeof h);
    nl_put(&m.n, RTA_DST, &ip, 4);
    CHECK(!rt_req(&m, &r) && r.n.nlmsg_type == RTM_NEWROUTE, "cannot inspect endpoint route");
    unsigned *oif = nl_attr(&r.n, sizeof h, RTA_OIF, NULL);
    unsigned char *gw = nl_attr(&r.n, sizeof h, RTA_GATEWAY, &n);
    CHECK(oif && *oif, "invalid uplink");
    CHECK(!nl_attr(&r.n, sizeof h, RTA_VIA, NULL) && (!gw || n == 4), "expected IPv4 gateway");
    if (!gw) return;
    int err = rt_set(RTM_NEWROUTE, *oif, via, gw);
    if (err == -EEXIST) return; // an existing host route stays its owner's
    CHECK(!err, "cannot reserve endpoint route");
    undo[pins].ifi = *oif, memcpy(undo[pins].gw, gw, 4);
    snprintf(undo[pins].via, sizeof undo[pins].via, "%s", via);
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
