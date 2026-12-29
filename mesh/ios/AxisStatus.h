// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#import <Foundation/Foundation.h>
#import <CommonCrypto/CommonHMAC.h>
#import <CommonCrypto/CommonDigest.h>
#import <arpa/inet.h>
#import <poll.h>
#import <unistd.h>

// Local status only. The OS passes a fresh capability with the VPN configuration.
// No membership key, invitation, route or control command crosses this socket.
enum { TagBytes = CC_SHA256_DIGEST_LENGTH, QueryBytes = TagBytes + sizeof(in_port_t) };

static struct sockaddr_in loopback(in_port_t port) {
    return (struct sockaddr_in){.sin_len=sizeof(struct sockaddr_in), .sin_family=AF_INET,
        .sin_port=port, .sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
}

static int statusSocket(struct sockaddr_in *addr) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    socklen_t len = sizeof *addr;
    if (fd >= 0 && (bind(fd, (void *)addr, len) || getsockname(fd, (void *)addr, &len))) {
        close(fd);
        return -1;
    }
    return fd;
}

static NSDictionary *newStatusConfig(void) {
    struct sockaddr_in addr = loopback(0);
    int fd = statusSocket(&addr);
    if (fd < 0) return nil;
    close(fd);
    uint8_t key[TagBytes];
    arc4random_buf(key, sizeof key);
    return @{@"port":@(ntohs(addr.sin_port)), @"key":[NSData dataWithBytes:key length:sizeof key]};
}

static NSData *statusFrame(NSData *key, NSData *payload) {
    NSMutableData *frame = [NSMutableData dataWithLength:TagBytes];
    CCHmac(kCCHmacAlgSHA256, key.bytes, key.length, payload.bytes, payload.length, frame.mutableBytes);
    [frame appendData:payload];
    return frame;
}

static NSData *statusBody(NSData *key, const uint8_t *frame, ssize_t length) {
    if (length < TagBytes + QueryBytes) return nil;
    uint8_t tag[TagBytes];
    CCHmac(kCCHmacAlgSHA256, key.bytes, key.length, frame + TagBytes, length - TagBytes, tag);
    if (timingsafe_bcmp(frame, tag, TagBytes)) return nil;
    return [NSData dataWithBytes:frame + TagBytes length:length - TagBytes];
}

static dispatch_source_t serveStatus(NSDictionary *config, NSData *(^snapshot)(void)) {
    NSData *key = config[@"key"];
    struct sockaddr_in addr = loopback(htons([config[@"port"] unsignedShortValue]));
    if (!addr.sin_port || key.length != TagBytes) return nil;
    int fd = statusSocket(&addr);
    if (fd < 0) return nil;
    // Darwin's default UDP send limit can be smaller than a full roster.
    int capacity = UINT16_MAX;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &capacity, sizeof capacity);
    dispatch_source_t source = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, fd, 0,
        dispatch_queue_create("Xtrim.status", DISPATCH_QUEUE_SERIAL));
    dispatch_source_set_event_handler(source, ^{
        struct sockaddr_in src = {0};
        socklen_t len = sizeof src;
        uint8_t frame[TagBytes + QueryBytes + 1];
        ssize_t n = recvfrom(fd, frame, sizeof frame, MSG_DONTWAIT, (void *)&src, &len);
        if (n != TagBytes + QueryBytes || src.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) return;
        NSData *query = statusBody(key, frame, n);
        if (!query || memcmp(query.bytes, &src.sin_port, sizeof src.sin_port)) return;
        NSData *data = snapshot();
        if (!data.length) return;
        NSMutableData *payload = [query mutableCopy];
        [payload appendData:data];
        NSData *reply = statusFrame(key, payload);
        sendto(fd, reply.bytes, reply.length, MSG_DONTWAIT, (void *)&src, len);
    });
    dispatch_source_set_cancel_handler(source, ^{ close(fd); });
    dispatch_resume(source);
    return source;
}

// Called off the UI thread. Each response must match this socket and this poll.
static NSData *readStatus(NSDictionary *config) {
    NSData *key = config[@"key"];
    struct sockaddr_in addr = loopback(htons([config[@"port"] unsignedShortValue]));
    if (!addr.sin_port || key.length != TagBytes) return nil;
    struct sockaddr_in src = loopback(0);
    int fd = statusSocket(&src);
    if (fd < 0) return nil;
    uint8_t query[QueryBytes];
    memcpy(query, &src.sin_port, sizeof src.sin_port);
    arc4random_buf(query + sizeof src.sin_port, TagBytes);
    NSData *request = statusFrame(key, [NSData dataWithBytes:query length:sizeof query]);
    struct pollfd watch = {fd, POLLIN, 0};
    NSData *result = nil;
    if (!connect(fd, (void *)&addr, sizeof addr) &&
        send(fd, request.bytes, request.length, MSG_DONTWAIT) == (ssize_t)request.length &&
        poll(&watch, 1, 1000) > 0) { // one dashboard refresh
        uint8_t frame[UINT16_MAX];
        ssize_t n = recv(fd, frame, sizeof frame, MSG_DONTWAIT);
        NSData *body = statusBody(key, frame, n);
        if (body.length > QueryBytes && !memcmp(body.bytes, query, QueryBytes))
            result = [body subdataWithRange:NSMakeRange(QueryBytes, body.length - QueryBytes)];
    }
    close(fd);
    return result;
}
