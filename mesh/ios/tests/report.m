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

// Records what the provider hands to the system.
@interface Flow : NSObject
@property NSMutableArray *families;
@end
@implementation Flow
- (BOOL)writePackets:(NSArray<NSData *> *)packets withProtocols:(NSArray<NSNumber *> *)protocols {
    [self.families addObjectsFromArray:protocols];
    return YES;
}
@end

int main(void) {
    @autoreleasepool {
        uint8_t v4[20] = {0x45}, v6[40] = {0x60}, buffer[FLOW_MTU];
        Flow *flow = [Flow new];
        flow.families = [NSMutableArray array];
        deliver((id)flow,v4,sizeof v4);
        deliver((id)flow,v6,sizeof v6);
        assert([flow.families isEqual:(@[@(AF_INET),@(AF_INET6)])]);
        int ends[2];
        assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, ends));
        forward(ends[0],@[[NSData dataWithBytes:v4 length:sizeof v4],[NSData dataWithBytes:v6 length:sizeof v6],
                          [NSMutableData dataWithLength:FLOW_MTU + 1]]);
        assert(recv(ends[1],buffer,sizeof buffer,MSG_DONTWAIT) == sizeof v4);
        assert(recv(ends[1],buffer,sizeof buffer,MSG_DONTWAIT) == sizeof v6);
        assert(recv(ends[1],buffer,sizeof buffer,MSG_DONTWAIT) < 0);
        close(ends[0]); close(ends[1]);
        puts("IPv4 and IPv6 in both directions passed");
    }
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
        FlowMember members[] = {
            {.ip="192.0.2.2", .name="direct", .active=4, .exit="test-id", .subnet="192.168.1.0/24"},
            {.ip="192.0.2.3", .name="authenticated", .active=-1, .subnet="172.16.0.0/12", .local=1},
            {.ip="192.0.2.4", .name="inactive"}};
        report("192.0.2.1",members,3,1024,512,members[0].exit,"test");
        NSDictionary *s = [NSJSONSerialization JSONObjectWithData:receiver.snapshot options:0 error:NULL];
        NSArray *p = s[@"peers"];
        assert(p.count == 3);
        assert([p[0][@"exitId"] isEqual:s[@"selected"]] && !p[1][@"exitId"]);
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
        puts("Provider JSON: direct, authenticated and inactive flags passed");
    }
}
