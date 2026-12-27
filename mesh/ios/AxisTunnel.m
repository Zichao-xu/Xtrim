#import <NetworkExtension/NetworkExtension.h>
#import <arpa/inet.h>
#import <fcntl.h>
#import <unistd.h>
#import "flow.h"
#import "AxisStatus.h"

@interface AxisTunnel : NEPacketTunnelProvider
@property(atomic,copy) NSData *snapshot;
@property(atomic,copy) void (^started)(NSError *);
@property(atomic) BOOL stopping;
@property(atomic,strong) dispatch_group_t work;
@property(nonatomic,strong) dispatch_source_t reader;
@property(nonatomic,strong) dispatch_source_t statusSource;
@property(nonatomic,strong) dispatch_queue_t packets;
@property(nonatomic) int channel;
- (void)readPackets;
@end

// Mesh owns a single identity in this provider process. Its poll loop runs
// on a dedicated thread; never block a Network Extension callback queue.
static __weak AxisTunnel *provider;
static NSError *tunnelError(void) {
    return [NSError errorWithDomain:@"Xtrim" code:1 userInfo:nil];
}
// Both directions carry IPv4 and IPv6. The system trusts the family given here, not the packet.
static void deliver(NEPacketTunnelFlow *flow, const uint8_t *data, size_t n) {
    [flow writePackets:@[[NSData dataWithBytes:data length:n]] withProtocols:@[@(data[0]>>4 == 6 ? AF_INET6 : AF_INET)]];
}
static void forward(int channel, NSArray<NSData *> *packets) {
    for (NSData *data in packets)
        if (data.length <= FLOW_MTU) send(channel,data.bytes,data.length,0);
}
// "address/bits", or a host address
static NEIPv4Route *route(const char *cidr) {
    NSArray *part = [@(cidr) componentsSeparatedByString:@"/"];
    int bits = part.count > 1 ? [part[1] intValue] : 32;
    struct in_addr mask = {htonl(UINT32_MAX << (32 - bits))};
    return [[NEIPv4Route alloc] initWithDestinationAddress:part[0] subnetMask:@(inet_ntoa(mask))];
}
static int settings(const char *ip, const char *ip6, const FlowMember *members, int count, const char *dns, int exit6) {
    @autoreleasepool {
        AxisTunnel *t = provider;
        if (!t || t.stopping) return 0;
        NEPacketTunnelNetworkSettings *s = [[NEPacketTunnelNetworkSettings alloc]
            initWithTunnelRemoteAddress:@"127.0.0.1"];
        s.MTU = @(FLOW_MTU);
        s.IPv4Settings = [[NEIPv4Settings alloc] initWithAddresses:@[@(ip)] subnetMasks:@[@"255.255.255.255"]];
        // Purity captures everything: no IPv6 there, members included, until the exit carries it.
        if (exit6 || !t.protocolConfiguration.includeAllNetworks)
            s.IPv6Settings = [[NEIPv6Settings alloc] initWithAddresses:@[@(ip6)] networkPrefixLengths:@[@128]];
        NSMutableArray *routes = [NSMutableArray array], *routes6 = [NSMutableArray array];
        for (int i=0; i<count; i++) {
            [routes addObject:route(members[i].ip)];
            [routes6 addObject:[[NEIPv6Route alloc] initWithDestinationAddress:@(members[i].ip6) networkPrefixLength:@128]];
            if (members[i].subnet && !members[i].local) [routes addObject:route(members[i].subnet)];
        }
        if (dns) {
            [routes addObject:NEIPv4Route.defaultRoute];
            if (exit6) [routes6 addObject:NEIPv6Route.defaultRoute];
            s.DNSSettings = [[NEDNSSettings alloc] initWithServers:@[@(dns)]];
            s.DNSSettings.matchDomains = @[@""];
        }
        s.IPv4Settings.includedRoutes = routes;
        s.IPv6Settings.includedRoutes = routes6; // without IPv6 at the exit, other IPv6 stays local
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        __block BOOL ok = NO;
        [t setTunnelNetworkSettings:s completionHandler:^(NSError *error) {
            ok = !error;
            dispatch_semaphore_signal(done);
        }];
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        if (!ok || t.stopping) return 0;
        if (t.started) {
            dispatch_async(t.packets, ^{ [t readPackets]; });
            void (^complete)(NSError *) = t.started;
            t.started = nil;
            complete(nil);
        }
        return 1;
    }
}

static void report(const char *ip, const FlowMember *members, int count, uint64_t rx, uint64_t tx,
                   const char *selected, const char *version) {
    @autoreleasepool {
        NSMutableArray *peers = [NSMutableArray array];
        for (int i=0;i<count;i++) {
            FlowMember m = members[i];
            NSString *name = [NSString stringWithUTF8String:m.name];
            NSMutableDictionary *peer = [@{@"ip":@(m.ip), @"name":name ?: @"",
                                            @"active":m.active ? @YES : @NO} mutableCopy];
            if (m.exit) peer[@"exitId"] = @(m.exit);
            if (m.active > 0) peer[@"rtt"] = @(m.active);
            if (m.subnet) peer[@"subnet"] = @(m.subnet), peer[@"subnetLocal"] = m.local ? @YES : @NO;
            [peers addObject:peer];
        }
        NSDictionary *status = @{@"state":@"up", @"saved":@YES, @"ip":@(ip), @"peers":peers,
            @"core":@(version), @"selected":selected ? @(selected) : @"",
            @"rx":@(rx), @"tx":@(tx), @"time":@(NSProcessInfo.processInfo.systemUptime)};
        provider.snapshot = [NSJSONSerialization dataWithJSONObject:status options:0 error:NULL];
    }
}

@implementation AxisTunnel
- (void)readPackets {
    if (self.stopping) return;
    dispatch_queue_t queue = self.packets;
    __weak AxisTunnel *weak = self;
    [self.packetFlow readPacketsWithCompletionHandler:^(NSArray<NSData *> *packets, NSArray<NSNumber *> *families) {
        AxisTunnel *t = weak;
        if (!t || t.stopping) return;
        dispatch_async(queue, ^{
            if (t.stopping || t.packets != queue) return;
            forward(t.channel,packets);
            [t readPackets];
        });
    }];
}
- (void)startTunnelWithOptions:(NSDictionary *)options completionHandler:(void (^)(NSError *))completion {
    NSFileManager *fm = NSFileManager.defaultManager;
    NSURL *root = [fm URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject;
    NSURL *home = [root URLByAppendingPathComponent:@"Mesh" isDirectory:YES];
    NSDictionary *attrs = @{NSFilePosixPermissions:@0700,
                            NSFileProtectionKey:NSFileProtectionCompleteUntilFirstUserAuthentication};
    int pair[2];
    if (![fm createDirectoryAtURL:home withIntermediateDirectories:YES attributes:attrs error:NULL] ||
        ![home setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:NULL] ||
        socketpair(AF_UNIX,SOCK_DGRAM,0,pair)) return completion(tunnelError());
    int fd = pair[0], worker = pair[1];
    int space = FLOW_BURST * (FLOW_MTU + sizeof(struct sockaddr));
    if (setsockopt(fd,SOL_SOCKET,SO_RCVBUF,&space,sizeof space) ||
        setsockopt(worker,SOL_SOCKET,SO_RCVBUF,&space,sizeof space) ||
        fcntl(fd,F_SETFL,O_NONBLOCK)) {
        close(fd); close(worker);
        return completion(tunnelError());
    }
    self.stopping = NO;
    self.snapshot = nil;
    self.work = dispatch_group_create();
    dispatch_group_enter(self.work);
    provider = self;
    self.channel = fd;
    self.started = completion;
    self.packets = dispatch_queue_create("Xtrim.packets",DISPATCH_QUEUE_SERIAL);
    self.reader = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ,fd,0,self.packets);
    __weak AxisTunnel *weak = self;
    NETunnelProviderProtocol *protocol = (id)self.protocolConfiguration;
    NSString *selected = protocol.providerConfiguration[@"selected"];
    self.statusSource = serveStatus(protocol.providerConfiguration, ^NSData *{ return weak.snapshot; });
    dispatch_source_set_event_handler(self.reader, ^{
        uint8_t data[FLOW_MTU];
        for (int i=0;i<FLOW_BURST;i++) {
            ssize_t n = recv(fd,data,sizeof data,0);
            if (n<=0) break;
            deliver(weak.packetFlow,data,n);
        }
    });
    dispatch_source_set_cancel_handler(self.reader, ^{ close(fd); });
    dispatch_resume(self.reader);
    NSString *ticket = options[@"invitation"];
    if (![ticket isKindOfClass:NSString.class]) ticket = nil;
    [NSThread detachNewThreadWithBlock:^{
        @autoreleasepool {
            int rc = flow_run((PacketFlow){worker,settings,report,selected.UTF8String},home.fileSystemRepresentation,ticket.UTF8String);
            void (^complete)(NSError *) = self.started;
            self.started = nil;
            BOOL unexpected = rc && !self.stopping;
            @synchronized (self) { self.stopping = YES; }
            if (self.statusSource) dispatch_source_cancel(self.statusSource);
            dispatch_source_cancel(self.reader);
            dispatch_group_leave(self.work);
            if (complete) complete(tunnelError());
            else if (unexpected) [self cancelTunnelWithError:tunnelError()];
        }
    }];
}
- (void)stopTunnelWithReason:(NEProviderStopReason)reason completionHandler:(void (^)(void))completion {
    @synchronized (self) {
        if (!self.work) return completion();
        if (!self.stopping) flow_stop();
        self.stopping = YES;
    }
    dispatch_group_notify(self.work, self.packets, completion);
}
@end
