// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Exit DNS. The caller supplies the selected signed member's tunnel
// address after installing its host route. Never use the public endpoint.
#include "transport.h"
#ifdef __APPLE__
#include <SystemConfiguration/SystemConfiguration.h>
#endif

// Mesh service port, separate from the system resolver and port-53 redirects.
// Must match the OpenWrt gateway listener and firewall rule.
enum { ExitDNSPort = 42153 };

// Diagnostics must never fall back to the physical default route.
int tunnel_socket(const char *device, int kind) {
#ifdef _WIN32
    DWORD index = htonl(strtoul(device, NULL, 10));
#else
    unsigned index = if_nametoindex(device);
#endif
    if (!index) return -1;
    int fd = nonblock(socket(AF_INET, kind, 0));
    if (fd >= 0 &&
#ifdef _WIN32
        !setsockopt(fd, IPPROTO_IP, IP_UNICAST_IF, (const char *)&index, sizeof index)
#elif defined(__linux__)
        !setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, device, strlen(device) + 1)
#else
        !setsockopt(fd, IPPROTO_IP, IP_BOUND_IF, &index, sizeof index)
#endif
        ) return fd;
    if (fd >= 0) socket_close(fd);
    return -1;
}
// One non-blocking query through the tunnel device; the caller polls dns_answered.
int dns_probe(const char *address, const char *device, int standard, unsigned char q[17]) {
    struct sockaddr_in dst = {.sin_family = AF_INET, .sin_port = htons(standard ? 53 : ExitDNSPort)};
    if (inet_pton(AF_INET, address, &dst.sin_addr) != 1) return -1;
    int fd = tunnel_socket(device, SOCK_DGRAM);
    // RFC 1035: NS for the root. No dependency on a vendor test domain.
    static const unsigned char root[17] = {0,0, 1,0, 0,1, 0,0, 0,0, 0,0, 0, 0,2, 0,1};
    memcpy(q, root, sizeof root);
    randombytes(q, 2);
    if (fd >= 0 && !connect(fd, (struct sockaddr *)&dst, sizeof dst) && send(fd, (const char *)q, 17, 0) == 17)
        return fd;
    if (fd >= 0) socket_close(fd);
    return -1;
}
int dns_answered(int fd, const unsigned char q[17]) {
    unsigned char r[512];
    return recv(fd, (char *)r, sizeof r, 0) >= 17 && !memcmp(q, r, 2) && (r[2] & 0xf8) == 0x80 && !(r[3] & 15) &&
           !memcmp(q + 4, r + 4, 2) && !memcmp(q + 12, r + 12, 5) && (r[6] || r[7] || (r[2] & 2));
}

#ifdef __APPLE__
static SCDynamicStoreRef session;
static void restore_dns(void) {
    CFRelease(session);
}

void exit_dns(const char *address, const char *device) {
    // One active exit per host. Temporary values also disappear on a crash.
    session = SCDynamicStoreCreate(NULL, CFSTR("Xtrim Exit DNS"), NULL, NULL);
    CHECK(session && !atexit(restore_dns), "cannot open system DNS session");
    CFStringRef ip = CFStringCreateWithCString(NULL, address, kCFStringEncodingASCII);
    const void *servers[] = {ip}, *domains[] = {CFSTR("")};
    int port = ExitDNSPort, order = 1;
    const void *keys[] = {kSCPropNetDNSServerAddresses, kSCPropNetDNSServerPort,
                          kSCPropNetDNSSupplementalMatchDomains, kSCPropNetDNSSearchOrder,
                          kSCPropNetDNSSupplementalMatchOrders};
    CFNumberRef priority = CFNumberCreate(NULL, kCFNumberIntType, &order);
    const void *values[] = {CFArrayCreate(NULL, servers, 1, &kCFTypeArrayCallBacks),
                            CFNumberCreate(NULL, kCFNumberIntType, &port),
                            CFArrayCreate(NULL, domains, 1, &kCFTypeArrayCallBacks),
                            priority, CFArrayCreate(NULL, (const void **)&priority, 1, &kCFTypeArrayCallBacks)};
    CFDictionaryRef dns = CFDictionaryCreate(NULL, keys, values, sizeof keys / sizeof *keys,
                                              &kCFTypeDictionaryKeyCallBacks,
                                              &kCFTypeDictionaryValueCallBacks);
    Boolean added = SCDynamicStoreAddTemporaryValue(session,
        CFSTR("State:/Network/Service/Xtrim-Exit/DNS"), dns);
    CFRelease(dns);
    for (size_t i = 0; i < sizeof values / sizeof *values; i++)
        CFRelease(values[i]);
    CFRelease(ip);
    CHECK(added, "cannot reserve system exit DNS");
}
#endif
