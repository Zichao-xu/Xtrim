// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#import <NetworkExtension/NetworkExtension.h>
#import <Security/Security.h>
#if TARGET_OS_IOS
#import <UserNotifications/UserNotifications.h>
#endif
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
#if TARGET_OS_IOS
@property(atomic) BOOL appVisible;
@property(atomic) BOOL notified;
@property(nonatomic,copy) NSString *incident;
- (void)exitStatus:(NSString *)internet;
#endif
@end

// Mesh owns a single identity in this provider process. Its poll loop runs
// on a dedicated thread; never block a Network Extension callback queue.
static __weak AxisTunnel *provider;
static NSError *tunnelError(void) {
    return [NSError errorWithDomain:@"Xtrim" code:1 userInfo:nil];
}
static NSURL *meshHome(void) {
    NSURL *root = [NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory
                                                       inDomains:NSUserDomainMask].firstObject;
    return [root URLByAppendingPathComponent:@"Mesh" isDirectory:YES];
}
// Unlocks the administrator key of a network this phone started. It never leaves the device.
static NSData *deviceKey(void) {
    NSMutableDictionary *item = [@{(id)kSecClass:(id)kSecClassGenericPassword,
        (id)kSecAttrService:@"Xtrim", (id)kSecAttrAccount:@"administrator"} mutableCopy];
    NSMutableDictionary *query = [item mutableCopy];
    query[(id)kSecReturnData] = @YES;
    CFTypeRef found = NULL;
    OSStatus status = SecItemCopyMatching((__bridge CFDictionaryRef)query, &found);
    NSData *key = CFBridgingRelease(found);
    if (status == errSecSuccess) return key.length == 32 ? key : nil;
    if (status != errSecItemNotFound) return nil;
    NSMutableData *fresh = [NSMutableData dataWithLength:32];
    if (SecRandomCopyBytes(kSecRandomDefault, fresh.length, fresh.mutableBytes)) return nil;
    item[(id)kSecValueData] = fresh;
    item[(id)kSecAttrAccessible] = (id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly;
    return SecItemAdd((__bridge CFDictionaryRef)item, NULL) ? nil : fresh;
}

// One invitation at a time, on its own queue. A later round withdraws the earlier one.
static NSDictionary *invitation;
static int currentRound;
static _Thread_local int ownRound;
static NSObject *invitationLock(void) { return (id)AxisTunnel.class; }
static int offer(const char *text) {
    @autoreleasepool {
        @synchronized (invitationLock()) {
            if (ownRound != currentRound) return 0;
            if (text) invitation = @{@"state":@"ready", @"code":@(text)};
            return 1;
        }
    }
}
static void withdraw(void) {
    @synchronized (invitationLock()) { currentRound++; invitation = nil; }
}
static void invite(int seconds) {
    static dispatch_queue_t queue;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ queue = dispatch_queue_create("Xtrim.invite", DISPATCH_QUEUE_SERIAL); });
    int round;
    @synchronized (invitationLock()) {
        round = ++currentRound;
        invitation = @{@"state":@"preparing"};
    }
    dispatch_async(queue, ^{
        ownRound = round;
        if (!offer(NULL)) return;
        NSData *key = deviceKey();
        int rc = key ? flow_invite(meshHome().fileSystemRepresentation, key.bytes, seconds, offer) : -1;
        @synchronized (invitationLock()) {
            if (round == currentRound)
                invitation = @{@"state":!rc ? @"joined" : rc > 0 ? @"expired" : @"failed"};
        }
    });
}
// What the engine says, kept on this device: the way to tell where a connection stopped.
// Two files of at most LOG_BYTES, in the private home.
enum { LOG_BYTES = 256 * 1024 };
static void openLog(void) {
    NSString *path = [meshHome() URLByAppendingPathComponent:@"log"].path;
    if (!freopen(path.fileSystemRepresentation, "a", stderr)) return;
    dup2(fileno(stderr), fileno(stdout));
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0); // a reopened stream is no longer unbuffered
}
static void stampLog(void) {
    static off_t seen;
    off_t size = lseek(fileno(stderr), 0, SEEK_END);
    if (size < 0 || size == seen) return;
    if (size > LOG_BYTES) {
        NSString *path = [meshHome() URLByAppendingPathComponent:@"log"].path;
        rename(path.fileSystemRepresentation, [path stringByAppendingString:@".1"].fileSystemRepresentation);
        openLog();
    }
    char text[32];
    time_t t = time(NULL);
    struct tm now;
    strftime(text, sizeof text, "%m-%d %H:%M:%S", localtime_r(&t, &now));
    fprintf(stderr, "-- until %s\n", text);
    seen = lseek(fileno(stderr), 0, SEEK_END);
}
// "address/bits", or a host address
static NEIPv4Route *route(const char *cidr) {
    NSArray *part = [@(cidr) componentsSeparatedByString:@"/"];
    int bits = part.count > 1 ? [part[1] intValue] : 32;
    struct in_addr mask = {htonl(UINT32_MAX << (32 - bits))};
    return [[NEIPv4Route alloc] initWithDestinationAddress:part[0] subnetMask:@(inet_ntoa(mask))];
}
static int settings(const char *ip, const FlowMember *members, int count, const char *dns) {
    @autoreleasepool {
        AxisTunnel *t = provider;
        if (!t || t.stopping) return 0;
        NEPacketTunnelNetworkSettings *s = [[NEPacketTunnelNetworkSettings alloc]
            initWithTunnelRemoteAddress:@"127.0.0.1"];
        s.MTU = @(MESH_MTU);
        s.IPv4Settings = [[NEIPv4Settings alloc] initWithAddresses:@[@(ip)] subnetMasks:@[@"255.255.255.255"]];
        NSMutableArray *routes = [NSMutableArray array];
        for (int i=0; i<count; i++) {
            [routes addObject:route(members[i].ip)];
            if (members[i].subnet && !members[i].local) [routes addObject:route(members[i].subnet)];
        }
        if (dns) {
            [routes addObject:NEIPv4Route.defaultRoute];
            s.DNSSettings = [[NEDNSSettings alloc] initWithServers:@[@(dns)]];
            s.DNSSettings.matchDomains = @[@""];
            s.DNSSettings.matchDomainsNoSearch = YES;
#if __IPHONE_OS_VERSION_MAX_ALLOWED >= 260000 || __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
            if (@available(iOS 26.0, macOS 26.0, *)) s.DNSSettings.allowFailover = NO;
#endif
        }
        s.IPv4Settings.includedRoutes = routes;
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

static NSDictionary *exitMetrics(const char *json) {
    if (!json || !*json) return nil;
    NSData *data = [NSData dataWithBytes:json length:strlen(json)];
    NSDictionary *metrics = [NSJSONSerialization JSONObjectWithData:data options:0 error:NULL];
    if (![metrics isKindOfClass:NSDictionary.class] || !metrics.count) return nil;
    for (id value in metrics.allValues)
        if (value != NSNull.null && ![value isKindOfClass:NSString.class] &&
            ![value isKindOfClass:NSNumber.class]) return nil;
    return metrics;
}

static void report(const char *ip, const FlowMember *members, int count, uint64_t rx, uint64_t tx,
                   const char *selected, const char *version) {
    @autoreleasepool {
        stampLog();
        NSMutableArray *peers = [NSMutableArray array];
        for (int i=0;i<count;i++) {
            FlowMember m = members[i];
            NSString *name = [NSString stringWithUTF8String:m.name];
            NSMutableDictionary *peer = [@{@"ip":@(m.ip), @"name":name ?: @"",
                                            @"active":m.active ? @YES : @NO} mutableCopy];
            if (m.exit) peer[@"exitId"] = @(m.exit);
            if (m.path) peer[@"path"] = @(m.path);
            if (m.connection) peer[@"connection"] = @(m.connection);
            if (m.internet) peer[@"internet"] = @(m.internet);
            NSDictionary *metrics = exitMetrics(flow_exit_metrics(&m, selected));
            if (metrics) peer[@"exitMetrics"] = metrics;
            if (m.active > 0) peer[@"rtt"] = @(m.active);
            if (m.subnet) peer[@"subnet"] = @(m.subnet), peer[@"subnetLocal"] = m.local ? @YES : @NO;
            [peers addObject:peer];
        }
        NSDictionary *status = @{@"state":@"up", @"saved":@YES, @"ip":@(ip), @"peers":peers,
            @"core":@(version), @"selected":selected ? @(selected) : @"",
            @"rx":@(rx), @"tx":@(tx), @"time":@(NSProcessInfo.processInfo.systemUptime),
            @"admin":@([[meshHome() URLByAppendingPathComponent:@"admin.vault"] checkResourceIsReachableAndReturnError:NULL])};
#if TARGET_OS_IOS
        NSString *internet = nil;
        for (NSDictionary *peer in peers)
            if ([peer[@"exitId"] isEqual:status[@"selected"]]) internet = peer[@"internet"];
        [provider exitStatus:internet];
#endif
        provider.snapshot = [NSJSONSerialization dataWithJSONObject:status options:0 error:NULL];
    }
}

@implementation AxisTunnel
#if TARGET_OS_IOS
- (void)handleAppMessage:(NSData *)message completionHandler:(void (^)(NSData *))completion {
    NSString *state = [[NSString alloc] initWithData:message encoding:NSUTF8StringEncoding];
    if ([state isEqual:@"visible"] || [state isEqual:@"hidden"]) self.appVisible = [state isEqual:@"visible"];
    NSData *reply = nil;
    if ([state hasPrefix:@"invite "] && !self.stopping) invite([state substringFromIndex:7].intValue);
    if ([state isEqual:@"withdraw"]) withdraw();
    if ([state isEqual:@"invitation"]) {
        @synchronized (invitationLock()) {
            reply = [NSJSONSerialization dataWithJSONObject:invitation ?: @{@"state":@"none"} options:0 error:NULL];
        }
    }
    if (completion) completion(reply);
}

// Only an explicit recovery, withdrawal or stop ends an incident. The extension
// consumes Mesh reports and never schedules a separate network check.
- (void)exitStatus:(NSString *)internet {
    @synchronized (self) {
        if (!internet || [internet isEqual:@"online"]) {
            if (!self.incident) return;
            UNUserNotificationCenter *center = UNUserNotificationCenter.currentNotificationCenter;
            [center removePendingNotificationRequestsWithIdentifiers:@[self.incident]];
            [center removeDeliveredNotificationsWithIdentifiers:@[self.incident]];
            self.incident = nil;
            self.notified = NO;
            return;
        }
        if (self.stopping || self.incident || ![internet isEqual:@"offline"]) return;
        NSString *token = NSUUID.UUID.UUIDString;
        self.incident = token;
        if (self.appVisible) return;
        [UNUserNotificationCenter.currentNotificationCenter getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *settings) {
            if (settings.authorizationStatus != UNAuthorizationStatusAuthorized &&
                settings.authorizationStatus != UNAuthorizationStatusProvisional) return;
            @synchronized (self) {
                if (self.stopping || self.appVisible || ![token isEqual:self.incident]) return;
                UNMutableNotificationContent *content = [UNMutableNotificationContent new];
                content.title = @"Xtrim";
                content.body = @"当前出口暂时无法上网，点按查看连接状态。";
                UNNotificationRequest *request = [UNNotificationRequest requestWithIdentifier:token
                    content:content trigger:nil];
                [UNUserNotificationCenter.currentNotificationCenter addNotificationRequest:request withCompletionHandler:^(NSError *error) {
                    @synchronized (self) {
                        if (error) return;
                        if (!self.stopping && [token isEqual:self.incident]) self.notified = YES;
                        else [UNUserNotificationCenter.currentNotificationCenter removeDeliveredNotificationsWithIdentifiers:@[token]];
                    }
                }];
            }
        }];
    }
}
#endif
- (void)readPackets {
    if (self.stopping) return;
    dispatch_queue_t queue = self.packets;
    __weak AxisTunnel *weak = self;
    [self.packetFlow readPacketsWithCompletionHandler:^(NSArray<NSData *> *packets, NSArray<NSNumber *> *families) {
        AxisTunnel *t = weak;
        if (!t || t.stopping) return;
        dispatch_async(queue, ^{
            if (t.stopping || t.packets != queue) return;
            for (NSUInteger i=0;i<packets.count;i++) {
                NSData *data = packets[i];
                if (families[i].intValue == AF_INET && data.length <= FLOW_MTU)
                    send(t.channel,data.bytes,data.length,0);
            }
            [t readPackets];
        });
    }];
}
- (void)startTunnelWithOptions:(NSDictionary *)options completionHandler:(void (^)(NSError *))completion {
    NSFileManager *fm = NSFileManager.defaultManager;
    NSURL *home = meshHome();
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
    self.statusSource = serveStatus(protocol.providerConfiguration, ^NSData *{
        AxisTunnel *t = weak;
        NSData *data = t.snapshot;
#if TARGET_OS_IOS
        if (t.notified && data.length && selected.length) {
            NSMutableDictionary *reply = [NSJSONSerialization JSONObjectWithData:data
                options:NSJSONReadingMutableContainers error:NULL];
            if (reply) {
                reply[@"notifiedExit"] = selected;
                return [NSJSONSerialization dataWithJSONObject:reply options:0 error:NULL];
            }
        }
#endif
        return data;
    });
    dispatch_source_set_event_handler(self.reader, ^{
        uint8_t data[FLOW_MTU];
        for (int i=0;i<FLOW_BURST;i++) {
            ssize_t n = recv(fd,data,sizeof data,0);
            if (n<=0) break;
            [weak.packetFlow writePackets:@[[NSData dataWithBytes:data length:n]] withProtocols:@[@(AF_INET)]];
        }
    });
    dispatch_source_set_cancel_handler(self.reader, ^{ close(fd); });
    dispatch_resume(self.reader);
    NSString *ticket = options[@"invitation"];
    if (![ticket isKindOfClass:NSString.class]) ticket = nil;
    BOOL create = !ticket && [options[@"create"] isEqual:@YES];
    [NSThread detachNewThreadWithBlock:^{
        @autoreleasepool {
            openLog();
            NSData *founder = create ? deviceKey() : nil;
            int rc = flow_run((PacketFlow){worker,settings,report,selected.UTF8String,founder.bytes},
                              home.fileSystemRepresentation,ticket.UTF8String);
            withdraw();
            void (^complete)(NSError *) = self.started;
            self.started = nil;
            BOOL unexpected = rc && !self.stopping;
            @synchronized (self) { self.stopping = YES; }
#if TARGET_OS_IOS
            [self exitStatus:nil];
#endif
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
