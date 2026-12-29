// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

#import <NetworkExtension/NetworkExtension.h>

// The first matching rule wins. Never install a wildcard disconnect.
static NSArray<NEOnDemandRule *> *guardRules(NSArray<NSString *> *names) {
    NEOnDemandRuleConnect *connect = [NEOnDemandRuleConnect new];
    if (!names.count) return @[connect];
    NEOnDemandRuleDisconnect *trusted = [NEOnDemandRuleDisconnect new];
    trusted.interfaceTypeMatch = NEOnDemandRuleInterfaceTypeWiFi;
    trusted.SSIDMatch = names;
    return @[trusted, connect];
}

// Selecting another VPN disables this one but keeps its On Demand setting,
// which acts again once this one is enabled. Never report that as off.
static NSDictionary *guardState(BOOL enabled, BOOL onDemand, BOOL purity) {
    return @{@"guard":@(onDemand), @"guardInactive":@(onDemand && !enabled && !purity)};
}

// Purity is a full-tunnel policy. Keep the previous Wi-Fi list inert until
// the user explicitly returns to manual control.
static BOOL purityRequested(NETunnelProviderProtocol *p) {
    return p.providerConfiguration[@"pausedWiFi"] != nil || p.includeAllNetworks;
}

static BOOL configurePurity(NETunnelProviderProtocol *p, NSArray *names, BOOL enabled) {
    NSMutableDictionary *config = [p.providerConfiguration mutableCopy];
    if (enabled) {
        NSString *node = config[@"selected"];
        if (![node isKindOfClass:NSString.class] || node.length != 64) return NO;
        config[@"pausedWiFi"] = names ?: @[];
    } else {
        [config removeObjectForKey:@"pausedWiFi"];
    }
    p.providerConfiguration = config;
    p.includeAllNetworks = enabled;
    p.excludeLocalNetworks = !enabled;
    if (@available(iOS 16.4, macOS 13.3, *)) {
        p.excludeAPNs = !enabled;
        p.excludeCellularServices = !enabled;
    }
    if (@available(iOS 17.4, macOS 14.4, *)) p.excludeDeviceCommunication = !enabled;
    return YES;
}

static BOOL purityConfigured(NETunnelProviderProtocol *p, NSArray<NEOnDemandRule *> *rules) {
    if (!p.includeAllNetworks || p.excludeLocalNetworks || p.disconnectOnSleep ||
        [p.providerConfiguration[@"selected"] length] != 64 || rules.count != 1 ||
        rules.firstObject.action != NEOnDemandRuleActionConnect ||
        rules.firstObject.interfaceTypeMatch != NEOnDemandRuleInterfaceTypeAny ||
        rules.firstObject.SSIDMatch.count) return NO;
    if (@available(iOS 16.4, macOS 13.3, *))
        if (p.excludeAPNs || p.excludeCellularServices) return NO;
    if (@available(iOS 17.4, macOS 14.4, *))
        if (p.excludeDeviceCommunication) return NO;
    return YES;
}
