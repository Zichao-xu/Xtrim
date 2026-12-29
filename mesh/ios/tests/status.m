// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Exercise the exact provider and client code on Apple's socket stack.
#import "../AxisStatus.h"
#include <assert.h>

static void checkClient(NSDictionary *config, NSData *sample) {
    for (int i = 0; i < 100; i++) assert([readStatus(config) isEqual:sample]);
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        NSData *sample = [@"{\"state\":\"up\",\"ip\":\"192.0.2.1\"}" dataUsingEncoding:NSUTF8StringEncoding];
        if (argc == 2) {
            NSData *input = NSFileHandle.fileHandleWithStandardInput.readDataToEndOfFile;
            NSDictionary *config = [NSPropertyListSerialization propertyListWithData:input
                options:0 format:nil error:NULL];
            checkClient(config, sample);
            return 0;
        }
        NSDictionary *config = newStatusConfig();
        assert(config && !readStatus(nil));
        dispatch_source_t server = serveStatus(config, ^NSData *{ return sample; });
        assert(server);
        assert(!serveStatus(config, ^NSData *{ return sample; }));
        // Pass the configuration privately to a separate client process.
        NSPipe *pipe = [NSPipe pipe];
        NSTask *client = [NSTask new];
        client.executableURL = [NSURL fileURLWithPath:@(argv[0])];
        client.arguments = @[@"client"];
        client.standardInput = pipe;
        assert([client launchAndReturnError:NULL]);
        [pipe.fileHandleForWriting writeData:[NSPropertyListSerialization dataWithPropertyList:config
            format:NSPropertyListBinaryFormat_v1_0 options:0 error:NULL]];
        [pipe.fileHandleForWriting closeFile];
        [client waitUntilExit];
        assert(client.terminationStatus == 0);
        NSMutableDictionary *other = [config mutableCopy];
        other[@"key"] = newStatusConfig()[@"key"];
        assert(!readStatus(other));
        NSMutableData *bad = [statusFrame(config[@"key"], [NSMutableData dataWithLength:QueryBytes]) mutableCopy];
        ((uint8_t *)bad.mutableBytes)[TagBytes] ^= 1;
        assert(!statusBody(config[@"key"], bad.bytes, bad.length));
        assert(!statusBody(config[@"key"], bad.bytes, -1));
        dispatch_source_cancel(server);
        NSDictionary *next = newStatusConfig();
        NSData *large = [NSMutableData dataWithLength:32768];
        dispatch_source_t full = serveStatus(next, ^NSData *{ return large; });
        assert(full && [readStatus(next) isEqual:large]);
        dispatch_source_cancel(full);
        puts("100/100 reports, collision, missing config, wrong key, truncated and modified data passed");
    }
}
