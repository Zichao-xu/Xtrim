// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// resolvectl/resolvconf own the DNS state. Undo only what this process set.
static char dns_undo[128];
static void restore_dns(void) {
    if (system(dns_undo)) fprintf(stderr, "Xtrim: check DNS configuration\n");
}
static void exit_dns(const char *address, const char *iface) {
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
