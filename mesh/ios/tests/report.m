// Build the provider on macOS and exercise its actual JSON encoder.
#import "../../../app/gui/ios/Tunnel/AxisTunnel.m"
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
        const char *hosts[] = {"192.0.2.2","192.0.2.3","192.0.2.4"};
        const char *names[] = {"direct","authenticated","inactive"};
        int active[] = {4,-1,0};
        const char *exits[] = {"test-id",NULL,NULL};
        report("192.0.2.1",hosts,names,active,3,1024,512,exits,exits[0],"test");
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
        puts("Provider JSON: direct, authenticated and inactive flags passed");
    }
}
