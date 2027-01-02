// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
// Apple systems send every ordinary lookup to the chosen exit while the tunnel is up. To reach that
// exit from a new network we first need these names, so ask on the physical interfaces themselves.
#include <dns_sd.h>
#include <ifaddrs.h>
#include <net/if.h>
enum { LOOKUP_MS = 5000 };
typedef struct { const Name *name; Addr *out; int found, answered; } Lookup; // answered: by this interface
static void lookup_answer(DNSServiceRef ref, DNSServiceFlags flags, uint32_t link, DNSServiceErrorType error,
                          const char *host, const struct sockaddr *address, uint32_t ttl, void *context) {
    Lookup *l = context;
    Addr a = {0};
    l->answered = 1;
    if (error || !address || address->sa_family != AF_INET) return;
    memcpy(&a.v4, address, sizeof a.v4);
    struct addrinfo one = {.ai_addr = &a.sa};
    Addr chosen = {0};
    // A real address wins over a proxy's, whichever arrives first.
    if ((l->found && !synthetic(l->out)) || !select_service(&one, l->name->preset, l->name->broker, &chosen)) return;
    *l->out = chosen;
    l->found = 1;
}
// 1 found, -1 no answer there, 0 no physical interface to ask
static int outer_lookup(const Name *n, Addr *out) {
    struct ifaddrs *list;
    if (getifaddrs(&list)) return 0;
    Lookup l = {.name = n, .out = out};
    int asked = 0;
    for (struct ifaddrs *it = list; it && !(l.found && !synthetic(out)); it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || !strncmp(it->ifa_name, "utun", 4) ||
            !strncmp(it->ifa_name, "ipsec", 5) ||
            (it->ifa_flags & (IFF_UP|IFF_RUNNING|IFF_LOOPBACK)) != (IFF_UP|IFF_RUNNING)) continue;
        unsigned link = if_nametoindex(it->ifa_name);
        DNSServiceRef ref;
        if (!link || DNSServiceGetAddrInfo(&ref, kDNSServiceFlagsTimeout, link, kDNSServiceProtocol_IPv4,
                                           n->host, lookup_answer, &l)) continue;
        asked = 1;
        l.answered = 0; // two networks at once: a proxy on one must not hide the answer of the other
        struct pollfd p = {DNSServiceRefSockFD(ref), POLLIN, 0};
        for (int64_t end = millis() + LOOKUP_MS; !l.answered && millis() < end;)
            if (poll(&p, 1, end - millis()) <= 0 || DNSServiceProcessResult(ref)) break;
        DNSServiceRefDeallocate(ref);
    }
    freeifaddrs(list);
    return l.found ? 1 : -asked;
}
