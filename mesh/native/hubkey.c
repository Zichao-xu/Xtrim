#include "wan.h"

Addr hubs[FAMILIES];

int valid_address(const Addr *a) {
    if (a->sa.sa_family == AF_INET) {
        uint32_t u = ntohl(a->v4.sin_addr.s_addr);
        return u && (u >> 24) != 127 && (u >> 16) != 0xa9fe && (u >> 28) < 14;
    }
    if (a->sa.sa_family != AF_INET6)
        return 0;
    const struct in6_addr *v = &a->v6.sin6_addr;
    return !IN6_IS_ADDR_UNSPECIFIED(v) && !IN6_IS_ADDR_LOOPBACK(v) && !IN6_IS_ADDR_MULTICAST(v) &&
           !IN6_IS_ADDR_LINKLOCAL(v) && !IN6_IS_ADDR_V4MAPPED(v);
}

uint8_t hub_public[32];

void addresses(const char *ips, const Policy *p) {
    char buf[128];
    CHECK(strlen(ips) < sizeof buf, "invalid hub addresses");
    strcpy(buf, ips);
    memset(hubs, 0, sizeof hubs);
    char *rest = buf, *host;
    while (rest) {
        host = rest;
        rest = strchr(host, ',');
        if (rest) *rest++ = 0;
        int f = strchr(host, ':') != NULL;
        Addr *a = hubs + f;
        CHECK(!a->sa.sa_family, "use one reachable address per family");
        a->sa.sa_family = family(f);
        *port(a) = htons(HUB_PORT);
        CHECK(inet_pton(family(f), host, ipbytes(a)) == 1 && valid_address(a),
              "use one reachable address per family");
        if (!f && p)
            for (int j = 0; j < p->count; j++)
                CHECK(strcmp(host, p->nodes[j].ip), "hub address overlaps a member");
    }
}
