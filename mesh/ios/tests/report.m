// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Build the provider on macOS and exercise its actual JSON encoder.
#import "../AxisTunnel.m"
#include <assert.h>

int flow_run(PacketFlow io, const char *home, const char *invitation) { abort(); }
void flow_stop(void) { abort(); }

@interface Receiver : NSObject
@property(atomic,copy) NSData *snapshot;
@end
@implementation Receiver
@end

int main(void) {
    // Exercise Darwin's datagram accounting with both readers paused.
    int pair[2], space = FLOW_BURST * (FLOW_MTU + sizeof(struct sockaddr));
    assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    char data[FLOW_MTU] = {0};
    for (int i=0;i<2;i++) {
        assert(!setsockopt(pair[i],SOL_SOCKET,SO_RCVBUF,&space,sizeof space));
        for (int j=0;j<FLOW_BURST;j++)
            assert(send(pair[1-i],data,sizeof data,MSG_DONTWAIT)==sizeof data);
    }
    for (int i=0;i<2;i++) {
        for (int j=0;j<FLOW_BURST;j++)
            assert(recv(pair[i],data,sizeof data,MSG_DONTWAIT)==sizeof data);
        close(pair[i]);
    }
    puts("Full-duplex packet burst passed");
    @autoreleasepool {
        Receiver *receiver = [Receiver new];
        provider = (id)receiver;
        NSString *timeline = [@"" stringByPaddingToLength:300 withString:@"01234" startingAtIndex:0];
        NSString *recent = [@"" stringByPaddingToLength:3800 withString:@"10,2000,1;" startingAtIndex:0];
        NSString *json = [NSString stringWithFormat:
            @"{\"version\":\"test\",\"incidents\":2,\"onlineMs\":4294967297,"
             "\"open\":true,\"persisted\":false,\"score\":91.5,\"recoveryRate\":null,"
             "\"timeline\":\"%@\",\"recent\":\"%@\"}", timeline, recent];
        const char *metrics = json.UTF8String;
        FlowMember members[] = {
            {.ip="192.0.2.2", .name="direct", .active=4, .path="direct", .connection="connected",
             .internet="offline", .exit="test-id", .subnet="192.168.1.0/24", .exit_metrics=metrics},
            {.ip="192.0.2.3", .name="authenticated", .active=-1, .path="relay", .connection="connected",
             .subnet="172.16.0.0/12", .local=1, .exit_metrics=metrics},
            {.ip="192.0.2.4", .name="inactive", .path="recovering", .connection="searching",
             .exit="other-id", .exit_metrics=metrics}};
        report("192.0.2.1",members,3,1024,512,members[0].exit,"test");
        NSDictionary *s = [NSJSONSerialization JSONObjectWithData:receiver.snapshot options:0 error:NULL];
        NSArray *p = s[@"peers"];
        assert(p.count == 3);
        assert([p[0][@"path"] isEqual:@"direct"] && [p[0][@"internet"] isEqual:@"offline"]);
        assert([p[1][@"path"] isEqual:@"relay"] && !p[1][@"internet"]);
        assert([p[2][@"path"] isEqual:@"recovering"] && !p[2][@"internet"]);
        assert([p[0][@"connection"] isEqual:@"connected"] && [p[1][@"connection"] isEqual:@"connected"]);
        assert([p[2][@"connection"] isEqual:@"searching"]);
        assert([p[0][@"exitId"] isEqual:s[@"selected"]] && !p[1][@"exitId"]);
        NSDictionary *stats = p[0][@"exitMetrics"];
        assert([stats isKindOfClass:NSDictionary.class] && !p[1][@"exitMetrics"] && !p[2][@"exitMetrics"]);
        assert([stats[@"version"] isEqual:@"test"] && [stats[@"incidents"] intValue] == 2);
        assert([stats[@"timeline"] isEqual:timeline] && [stats[@"recent"] isEqual:recent]);
        assert([stats[@"onlineMs"] longLongValue] == 4294967297LL && [stats[@"score"] doubleValue] == 91.5);
        assert([stats[@"open"] isEqual:@YES] && [stats[@"persisted"] isEqual:@NO] && stats[@"recoveryRate"] == NSNull.null);
        for (NSString *key in @[@"open", @"persisted"])
            assert(CFGetTypeID((__bridge CFTypeRef)stats[key]) == CFBooleanGetTypeID());
        assert([s[@"core"] isEqual:@"test"]);
        for (NSDictionary *peer in p)
            assert(CFGetTypeID((__bridge CFTypeRef)peer[@"active"]) == CFBooleanGetTypeID());
        assert([p[0][@"active"] boolValue] && [p[0][@"rtt"] intValue] == 4);
        assert([p[1][@"active"] boolValue] && !p[1][@"rtt"]);
        assert(![p[2][@"active"] boolValue] && !p[2][@"rtt"]);
        assert([p[0][@"subnet"] isEqual:@"192.168.1.0/24"] && ![p[0][@"subnetLocal"] boolValue]);
        assert([p[1][@"subnetLocal"] boolValue] && !p[2][@"subnet"] && !p[2][@"subnetLocal"]);
        const char *cidr[] = {"192.0.2.2","192.168.1.0/24","172.16.0.0/12","10.0.0.0/8"};
        NSArray *masks = @[@"255.255.255.255",@"255.255.255.0",@"255.240.0.0",@"255.0.0.0"];
        for (int i=0;i<4;i++) assert([route(cidr[i]).destinationSubnetMask isEqual:masks[i]]);
        assert([route(cidr[1]).destinationAddress isEqual:@"192.168.1.0"]);
        puts("Provider routes: hosts and subnets passed");
        const char *invalid[] = {NULL, "", "{", "[]", "{}", "null", "{\"score\":[]}", "{\"score\":1}junk"};
        for (size_t i=0; i<sizeof invalid/sizeof invalid[0]; i++) {
            members[0].exit_metrics = invalid[i];
            report("192.0.2.1",members,1,1024,512,members[0].exit,"test");
            s = [NSJSONSerialization JSONObjectWithData:receiver.snapshot options:0 error:NULL];
            assert([s[@"peers"][0][@"internet"] isEqual:@"offline"] && !s[@"peers"][0][@"exitMetrics"]);
        }
        members[2].path = "unknown";
        members[2].connection = "no-uplink";
        report("192.0.2.1",members+2,1,1024,512,NULL,"test");
        s = [NSJSONSerialization JSONObjectWithData:receiver.snapshot options:0 error:NULL];
        assert([s[@"peers"][0][@"connection"] isEqual:@"no-uplink"] && !s[@"peers"][0][@"exitMetrics"]);
        puts("Provider JSON: activity, path, connection, exit status and metrics passed");
    }
}
