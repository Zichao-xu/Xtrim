// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

#import <Flutter/Flutter.h>
#import <UserNotifications/UserNotifications.h>
#import "../../../../mesh/ios/AxisStatus.h"
#import "Guard.h"

@interface AxisBridge : NSObject <FlutterPlugin>
@property(nonatomic,strong) NETunnelProviderManager *manager;
@property(nonatomic,strong) NETunnelProviderSession *visibleSession;
@property(nonatomic) BOOL requestedAlerts;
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
    AxisBridge *bridge = [AxisBridge new];
    [registrar addMethodCallDelegate:bridge channel:channel];
    [[FlutterMethodChannel methodChannelWithName:@"xtrim/look" binaryMessenger:registrar.messenger]
        setMethodCallHandler:^(FlutterMethodCall *call, FlutterResult result) {
        NSUserDefaults *prefs = NSUserDefaults.standardUserDefaults;
        if ([call.method isEqual:@"background"]) {
            if ([@[@"original", @"register", @"accord"] containsObject:call.arguments])
                [prefs setObject:call.arguments forKey:@"background"];
            return result([prefs stringForKey:@"background"] ?: @"original");
        }
        if (![call.method isEqual:@"plain"]) return result(FlutterMethodNotImplemented);
        if ([call.arguments isKindOfClass:NSNumber.class])
            [prefs setBool:[call.arguments boolValue] forKey:@"plainLook"];
        result(@([prefs boolForKey:@"plainLook"]));
    }];
    [NSNotificationCenter.defaultCenter addObserver:bridge selector:@selector(invalidate:)
        name:NEVPNConfigurationChangeNotification object:nil];
    for (NSString *event in @[UIApplicationDidBecomeActiveNotification, UIApplicationWillResignActiveNotification])
        [NSNotificationCenter.defaultCenter addObserver:bridge selector:@selector(visibility:) name:event object:nil];
}

- (void)invalidate:(NSNotification *)notification {
    self.manager = nil;
}

// The extension cannot inspect UIApplication. Send just the presentation state
// over the system's app-to-provider channel, never via a shared preferences file.
- (void)visibility:(NSNotification *)note {
    BOOL active = UIApplication.sharedApplication.applicationState == UIApplicationStateActive &&
                  ![note.name isEqual:UIApplicationWillResignActiveNotification];
    NETunnelProviderSession *session = active ? (id)self.manager.connection : self.visibleSession;
    if (session.status != NEVPNStatusConnected) { self.visibleSession = nil; return; }
    if (active && self.visibleSession == session) return;
    NSData *message = [(active ? @"visible" : @"hidden") dataUsingEncoding:NSUTF8StringEncoding];
    BOOL sent = [session sendProviderMessage:message returnError:NULL responseHandler:nil];
    self.visibleSession = active && sent ? session : nil;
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
    NSMutableDictionary *base = [@{
        @"state":state, @"selected":protocol.providerConfiguration[@"selected"] ?: @"",
        @"saved":@([prefs boolForKey:@"joined"]),
        @"purity":@(purityRequested(protocol)),
        @"strict":@(self.manager.enabled && self.manager.onDemandEnabled &&
                     purityConfigured(protocol, self.manager.onDemandRules)),
        @"trusted":protocol.providerConfiguration[@"pausedWiFi"] ?:
                    self.manager.onDemandRules.firstObject.SSIDMatch ?: @[]
    } mutableCopy];
    [base addEntriesFromDictionary:guardState(self.manager.enabled, self.manager.onDemandEnabled,
                                              purityRequested(protocol))];
    [self visibility:nil];
    if (![state isEqual:@"up"]) return result(base);
    if (!self.requestedAlerts && [base[@"selected"] length] &&
        UIApplication.sharedApplication.applicationState == UIApplicationStateActive) {
        self.requestedAlerts = YES;
        UNUserNotificationCenter *center = UNUserNotificationCenter.currentNotificationCenter;
        [center getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *settings) {
            if (settings.authorizationStatus != UNAuthorizationStatusNotDetermined) return;
            dispatch_async(dispatch_get_main_queue(), ^{
                if (UIApplication.sharedApplication.applicationState == UIApplicationStateActive &&
                    session.status == NEVPNStatusConnected && session == self.manager.connection)
                    [center requestAuthorizationWithOptions:UNAuthorizationOptionAlert
                        completionHandler:^(BOOL granted, NSError *error) {}];
            });
        }];
    }
    NSDictionary *config = protocol.providerConfiguration;
    if (!config[@"key"]) {
        base[@"reconnect"] = @YES;
        return result(base);
    }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSData *data = readStatus(config);
        NSDictionary *reply = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:NULL] : nil;
        dispatch_async(dispatch_get_main_queue(), ^{
            if (session.status != NEVPNStatusConnected) return result(base);
            if (reply && [base[@"purity"] boolValue] && ![base[@"selected"] isEqual:reply[@"selected"]]) {
                base[@"strict"] = @NO;
                return result(base);
            }
            if (reply) [base addEntriesFromDictionary:reply];
            result(base);
        });
    });
}

- (void)run:(FlutterMethodCall *)call result:(FlutterResult)result provider:(NSString *)identifier {
    if ([call.method isEqual:@"status"]) return [self status:result];
    // The provider issues the invitation, so it stays valid while the app is in the background.
    NSString *message = [call.method isEqual:@"invite"]
        ? [NSString stringWithFormat:@"invite %d", [call.arguments intValue]]
        : [@[@"invitation", @"withdraw"] containsObject:call.method] ? call.method : nil;
    if (message) {
        NETunnelProviderSession *session = (id)self.manager.connection;
        BOOL sent = session.status == NEVPNStatusConnected &&
            [session sendProviderMessage:[message dataUsingEncoding:NSUTF8StringEncoding] returnError:NULL
                         responseHandler:^(NSData *data) {
            NSDictionary *reply = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:NULL] : nil;
            dispatch_async(dispatch_get_main_queue(), ^{ result(reply); });
        }];
        if (!sent) result(failure(@"invite"));
        return;
    }
    NETunnelProviderManager *manager = self.manager;
    NETunnelProviderProtocol *old = (id)manager.protocolConfiguration;
    if ([call.method isEqual:@"endPurity"]) {
        if (!purityRequested(old)) return result(failure(@"guard"));
        manager.onDemandRules = guardRules(old.providerConfiguration[@"pausedWiFi"]);
        manager.onDemandEnabled = NO;
        configurePurity(old, nil, NO);
        manager.protocolConfiguration = old;
        [manager saveToPreferencesWithCompletionHandler:^(NSError *error) {
            self.manager = nil;
            if (error) return result(failure(@"guard"));
            [manager.connection stopVPNTunnel];
            result(nil);
        }];
        return;
    }
    if (purityRequested(old)) return result(failure(@"purity"));
    if ([call.method isEqual:@"guard"]) {
        NSArray *names = call.arguments[@"trusted"];
        if (!manager.protocolConfiguration || ![names isKindOfClass:NSArray.class])
            return result(failure(@"guard"));
        for (NSString *name in names)
            if (![name isKindOfClass:NSString.class] || !name.length ||
                [name lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 32)
                return result(failure(@"guard"));
        manager.onDemandRules = guardRules(names);
        manager.onDemandEnabled = [call.arguments[@"enabled"] boolValue];
        if (manager.onDemandEnabled) manager.enabled = YES;
        [manager saveToPreferencesWithCompletionHandler:^(NSError *error) {
            self.manager = nil;
            result(error ? failure(@"guard") : nil);
        }];
        return;
    }
    if (manager.onDemandEnabled) return result(failure(@"automatic"));
    if ([call.method isEqual:@"stop"]) {
        [self.manager.connection stopVPNTunnel];
        return result(nil);
    }
    if (![call.method isEqual:@"start"]) return result(FlutterMethodNotImplemented);
    if (manager.connection.status != NEVPNStatusDisconnected &&
        manager.connection.status != NEVPNStatusInvalid) return result(failure(@"busy"));
    NETunnelProviderProtocol *p = [NETunnelProviderProtocol new];
    p.providerBundleIdentifier = identifier;
    p.serverAddress = @"Xtrim Mesh";
    NSMutableDictionary *config = [newStatusConfig() mutableCopy];
    if (!config) return result(failure(@"start"));
    BOOL purity = [call.arguments isKindOfClass:NSDictionary.class] && [call.arguments[@"purity"] boolValue];
    NSString *selected = [call.arguments isKindOfClass:NSDictionary.class]
        ? call.arguments[@"selected"] : old.providerConfiguration[@"selected"];
    if (selected && ![selected isKindOfClass:NSString.class]) return result(failure(@"start"));
    if (selected.length) {
        if (selected.length != 64) return result(failure(@"start"));
        config[@"selected"] = selected;
    }
    p.providerConfiguration = config;
    if (purity) {
        if (!configurePurity(p, manager.onDemandRules.firstObject.SSIDMatch, YES))
            return result(failure(@"start"));
        manager.onDemandRules = guardRules(@[]);
        manager.onDemandEnabled = YES;
    }
    manager.protocolConfiguration = p;
    manager.localizedDescription = @"Xtrim";
    manager.enabled = YES;
    NSString *ticket = [call.arguments isKindOfClass:NSString.class] ? call.arguments : nil;
    BOOL create = [call.arguments isKindOfClass:NSDictionary.class] && [call.arguments[@"create"] boolValue];
    [manager saveToPreferencesWithCompletionHandler:^(NSError *error) {
        self.manager = nil;
        if (error) return result(failure(@"permission"));
        [manager loadFromPreferencesWithCompletionHandler:^(NSError *loadError) {
            NSDictionary *options = ticket.length ? @{@"invitation":ticket} : create ? @{@"create":@YES} : nil;
            NETunnelProviderSession *session = (id)manager.connection;
            if (loadError) return result(failure(@"start"));
            if (purity) {
                NETunnelProviderProtocol *saved = (id)manager.protocolConfiguration;
                if (!manager.enabled || !manager.onDemandEnabled ||
                    !purityConfigured(saved, manager.onDemandRules) ||
                    ![selected isEqual:saved.providerConfiguration[@"selected"]])
                    return result(failure(@"purity"));
                // On Demand may already have started the new configuration.
                if (session.status == NEVPNStatusConnected || session.status == NEVPNStatusConnecting ||
                    session.status == NEVPNStatusReasserting) return result(nil);
            }
            if (![session startTunnelWithOptions:options andReturnError:NULL])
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
