#import <Flutter/Flutter.h>
#import "../../vendor/axis/platform/ios/AxisStatus.h"
#import <NetworkExtension/NetworkExtension.h>

@interface AxisBridge : NSObject <FlutterPlugin>
@property(nonatomic,strong) NETunnelProviderManager *manager;
@end

void AxisRegister(NSObject<FlutterPluginRegistrar> *registrar) {
    [AxisBridge registerWithRegistrar:registrar];
}

static FlutterError *failure(NSString *code) {
    return [FlutterError errorWithCode:code message:nil details:nil];
}

@implementation AxisBridge
+ (void)registerWithRegistrar:(NSObject<FlutterPluginRegistrar> *)registrar {
    FlutterMethodChannel *channel = [FlutterMethodChannel methodChannelWithName:@"xtrim/mesh"
                                                              binaryMessenger:registrar.messenger];
    [registrar addMethodCallDelegate:[AxisBridge new] channel:channel];
}

- (void)status:(FlutterResult)result {
    NETunnelProviderSession *session = (id)self.manager.connection;
    NSString *state = @"off";
    switch (session.status) {
        case NEVPNStatusConnecting: case NEVPNStatusReasserting: state = @"starting"; break;
        case NEVPNStatusDisconnecting: state = @"stopping"; break;
        case NEVPNStatusConnected: state = @"up"; break;
        default: break;
    }
    NSUserDefaults *prefs = NSUserDefaults.standardUserDefaults;
    if (session.status == NEVPNStatusConnected && ![prefs boolForKey:@"joined"])
        [prefs setBool:YES forKey:@"joined"];
    NETunnelProviderProtocol *protocol = (id)self.manager.protocolConfiguration;
    NSDictionary *base = @{@"state":state, @"selected":protocol.providerConfiguration[@"selected"] ?: @"", @"saved":@([prefs boolForKey:@"joined"])};
    if (![state isEqual:@"up"]) return result(base);
    NSDictionary *config = protocol.providerConfiguration;
    if (!config[@"key"]) return result(@{@"state":state, @"saved":@YES, @"reconnect":@YES});
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSData *data = readStatus(config);
        NSDictionary *reply = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:NULL] : nil;
        dispatch_async(dispatch_get_main_queue(), ^{
            if (session.status != NEVPNStatusConnected) return result(base);
            result(reply ?: base);
        });
    });
}

- (void)run:(FlutterMethodCall *)call result:(FlutterResult)result provider:(NSString *)identifier {
    if ([call.method isEqual:@"status"]) return [self status:result];
    if ([call.method isEqual:@"stop"]) {
        [self.manager.connection stopVPNTunnel];
        return result(nil);
    }
    if (![call.method isEqual:@"start"]) return result(FlutterMethodNotImplemented);
    NETunnelProviderManager *manager = self.manager;
    if (manager.connection.status != NEVPNStatusDisconnected &&
        manager.connection.status != NEVPNStatusInvalid) return result(failure(@"busy"));
    NETunnelProviderProtocol *p = [NETunnelProviderProtocol new];
    p.providerBundleIdentifier = identifier;
    p.serverAddress = @"Xtrim Mesh";
    NSMutableDictionary *config = [newStatusConfig() mutableCopy];
    if (!config) return result(failure(@"start"));
    NETunnelProviderProtocol *old = (id)manager.protocolConfiguration;
    NSString *selected = [call.arguments isKindOfClass:NSDictionary.class]
        ? call.arguments[@"selected"] : old.providerConfiguration[@"selected"];
    if (selected && ![selected isKindOfClass:NSString.class]) return result(failure(@"start"));
    if (selected.length) {
        if (selected.length != 64) return result(failure(@"start"));
        config[@"selected"] = selected;
    }
    p.providerConfiguration = config;
    manager.protocolConfiguration = p;
    manager.localizedDescription = @"Xtrim";
    manager.enabled = YES;
    NSString *ticket = [call.arguments isKindOfClass:NSString.class] ? call.arguments : nil;
    [manager saveToPreferencesWithCompletionHandler:^(NSError *error) {
        if (error) return result(failure(@"permission"));
        [manager loadFromPreferencesWithCompletionHandler:^(NSError *loadError) {
            NSDictionary *options = ticket.length ? @{@"invitation":ticket} : nil;
            NETunnelProviderSession *session = (id)manager.connection;
            if (loadError || ![session startTunnelWithOptions:options andReturnError:NULL])
                return result(failure(@"start"));
            result(nil);
        }];
    }];
}
- (void)handleMethodCall:(FlutterMethodCall *)call result:(FlutterResult)result {
    // Read the installed extension identifier after re-signing.
    NSURL *url = [NSBundle.mainBundle.builtInPlugInsURL URLByAppendingPathComponent:@"AxisTunnel.appex"];
    NSString *identifier = [NSBundle bundleWithURL:url].bundleIdentifier;
    if (!identifier) return result(failure(@"extension"));
    if (self.manager) return [self run:call result:result provider:identifier];
    [NETunnelProviderManager loadAllFromPreferencesWithCompletionHandler:^(NSArray *items, NSError *error) {
        if (error) return result(failure(@"permission"));
        for (NETunnelProviderManager *item in items) {
            NETunnelProviderProtocol *p = (id)item.protocolConfiguration;
            if ([p.providerBundleIdentifier isEqual:identifier]) self.manager = item;
        }
        if (!self.manager) self.manager = [NETunnelProviderManager new];
        [self run:call result:result provider:identifier];
    }];
}
@end
