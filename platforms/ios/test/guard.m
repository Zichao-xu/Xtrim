// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

#import "../ios/Runner/Guard.h"
#include <assert.h>

int main(void) {
    @autoreleasepool {
        NSArray *names = @[@"Studio", @"工作室"];
        NSArray<NEOnDemandRule *> *rules = guardRules(names);
        assert(rules.count == 2);
        assert(rules.firstObject.action == NEOnDemandRuleActionDisconnect);
        assert(rules.firstObject.interfaceTypeMatch == NEOnDemandRuleInterfaceTypeWiFi);
        assert([rules.firstObject.SSIDMatch isEqual:names]);
        assert(rules.lastObject.action == NEOnDemandRuleActionConnect);
        assert(rules.lastObject.interfaceTypeMatch == NEOnDemandRuleInterfaceTypeAny);
        assert(!rules.lastObject.SSIDMatch);
        rules = guardRules(@[]);
        assert(rules.count == 1 && rules.firstObject.action == NEOnDemandRuleActionConnect);
        // Another VPN took over: still saved, but not acting.
        assert([guardState(NO, YES, NO) isEqual:(@{@"guard":@YES, @"guardInactive":@YES})]);
        assert([guardState(YES, YES, NO) isEqual:(@{@"guard":@YES, @"guardInactive":@NO})]);
        assert([guardState(YES, NO, NO) isEqual:(@{@"guard":@NO, @"guardInactive":@NO})]);
        assert([guardState(NO, YES, YES)[@"guardInactive"] isEqual:@NO]);
        NETunnelProviderProtocol *p = [NETunnelProviderProtocol new];
        assert(!purityRequested(p));
        assert(!configurePurity(p, names, YES));
        NSString *node = [@"a" stringByPaddingToLength:64 withString:@"a" startingAtIndex:0];
        p.providerConfiguration = @{@"selected":node, @"port":@1};
        assert(configurePurity(p, names, YES));
        assert(purityRequested(p) && purityConfigured(p, rules));
        assert([p.providerConfiguration[@"pausedWiFi"] isEqual:names]);
        assert([p.providerConfiguration[@"selected"] isEqual:node]);
        assert([p.providerConfiguration[@"port"] isEqual:@1]);
        assert(!purityConfigured(p, guardRules(names)));
        p.excludeLocalNetworks = YES;
        assert(!purityConfigured(p, rules));
        p.excludeLocalNetworks = NO;
        p.includeAllNetworks = NO;
        assert(purityRequested(p) && !purityConfigured(p, rules));
        assert(configurePurity(p, nil, NO));
        assert(!purityRequested(p) && !p.includeAllNetworks && p.excludeLocalNetworks);
        assert([p.providerConfiguration[@"selected"] isEqual:node]);
        assert(configurePurity(p, @[], YES) && purityConfigured(p, rules));
        assert(purityRequested(p));
    }
}
