// Exit DNS. The caller supplies the selected signed member's tunnel
// address after installing its host route. Never use the public endpoint.
#include "transport.h"
#ifdef __APPLE__
#include <SystemConfiguration/SystemConfiguration.h>
#endif

// Mesh service port, separate from the system resolver and port-53 redirects.
// Must match the OpenWrt gateway listener and firewall rule.
enum { ExitDNSPort = 42153 };

int probe_dns(const char *address, const char *device, int standard) {
    struct sockaddr_in dst = {.sin_family = AF_INET, .sin_port = htons(standard ? 53 : ExitDNSPort)};
#ifdef _WIN32
    DWORD index = htonl(strtoul(device, NULL, 10));
#else
    unsigned index = if_nametoindex(device);
#endif
    if (!index || inet_pton(AF_INET, address, &dst.sin_addr) != 1)
        return 0;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return 0;
    int ok = 0;
    // RFC 1035: NS for the root. No dependency on a vendor test domain.
    unsigned char q[] = {0,0, 1,0, 0,1, 0,0, 0,0, 0,0, 0, 0,2, 0,1}, r[512];
    randombytes(q, 2);
#ifdef _WIN32
    if (!setsockopt(fd, IPPROTO_IP, IP_UNICAST_IF, (const char *)&index, sizeof index) &&
#elif defined(__linux__)
    if (!setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, device, strlen(device) + 1) &&
#else
    if (!setsockopt(fd, IPPROTO_IP, IP_BOUND_IF, &index, sizeof index) &&
#endif
        !connect(fd, (struct sockaddr *)&dst, sizeof dst)) {
        struct pollfd p = {.fd = fd, .events = POLLIN};
        // Use the same three one-second attempts as the gateway ping.
        for (int i = 0; i < 3; i++) {
            if (send(fd, q, sizeof q, 0) != sizeof q || poll(&p, 1, 1000) <= 0)
                continue;
            if (recv(fd, r, sizeof r, 0) >= (ssize_t)sizeof q &&
                !memcmp(q, r, 2) && (r[2] & 0xf8) == 0x80 && !(r[3] & 15) &&
                !memcmp(q + 4, r + 4, 2) && !memcmp(q + 12, r + 12, 5) &&
                (r[6] || r[7] || (r[2] & 2))) {
                ok = 1;
                break;
            }
        }
    }
    socket_close(fd);
    return ok;
}

#ifdef __APPLE__
static SCDynamicStoreRef session;
static void restore_dns(void) {
    CFRelease(session);
}

void exit_dns(const char *address, const char *device) {
    CHECK(probe_dns(address, device, 0), "exit DNS unavailable; check the gateway service and version");
    // One active exit per host. Temporary values also disappear on a crash.
    session = SCDynamicStoreCreate(NULL, CFSTR("AXIS Exit DNS"), NULL, NULL);
    CHECK(session && !atexit(restore_dns), "cannot open system DNS session");
    CFStringRef ip = CFStringCreateWithCString(NULL, address, kCFStringEncodingASCII);
    const void *servers[] = {ip}, *domains[] = {CFSTR("")};
    int port = ExitDNSPort, order = 1;
    const void *keys[] = {kSCPropNetDNSServerAddresses, kSCPropNetDNSServerPort,
                          kSCPropNetDNSSupplementalMatchDomains, kSCPropNetDNSSearchOrder};
    const void *values[] = {CFArrayCreate(NULL, servers, 1, &kCFTypeArrayCallBacks),
                            CFNumberCreate(NULL, kCFNumberIntType, &port),
                            CFArrayCreate(NULL, domains, 1, &kCFTypeArrayCallBacks),
                            CFNumberCreate(NULL, kCFNumberIntType, &order)};
    CFDictionaryRef dns = CFDictionaryCreate(NULL, keys, values, 4,
                                              &kCFTypeDictionaryKeyCallBacks,
                                              &kCFTypeDictionaryValueCallBacks);
    Boolean added = SCDynamicStoreAddTemporaryValue(session,
        CFSTR("State:/Network/Service/AXIS-Exit/DNS"), dns);
    CFRelease(dns);
    for (int i = 0; i < 4; i++)
        CFRelease(values[i]);
    CFRelease(ip);
    CHECK(added, "cannot reserve system exit DNS");
}
#endif
