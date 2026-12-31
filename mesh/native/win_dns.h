// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <fwpmu.h>
#include "resolver.h"

// Windows can race DNS queries on all adapters. Changing the DNS preference
// on the tunnel alone cannot constrain the other copies. Use a dynamic WFP
// session so connection teardown, including a process crash, removes all rules.
// SDK fwpmu.h identifiers omitted by the MinGW headers in the pinned Zig.
static const GUID dns_v4 = {0xc38d57d1,0x05a7,0x4c33,{0x90,0x4f,0x7f,0xbc,0xee,0xe6,0x0e,0x82}};
static const GUID dns_v6 = {0x4a72393b,0x319f,0x44bc,{0x84,0xc3,0xba,0x54,0xdc,0xb3,0xb6,0xb4}};
static const GUID dns_port = {0xc35a604d,0xd22b,0x4e1a,{0x91,0xb4,0x68,0xf6,0x74,0xee,0x67,0x4b}};
static const GUID dns_protocol = {0x3971ef2b,0x623e,0x4f9a,{0x8c,0xb1,0x6e,0x79,0xb8,0x06,0xb9,0xa7}};
static const GUID dns_address = {0xb235ae9a,0x1d64,0x49b8,{0xa4,0x4c,0x5f,0xf3,0xd9,0x09,0x50,0x45}};
static const GUID dns_interface = {0x4cd62a49,0x59c3,0x4969,{0xb7,0xf3,0xbd,0xa5,0xd3,0x28,0x90,0xa4}};

#ifndef FWPM_SESSION_FLAG_DYNAMIC
#define FWPM_SESSION_FLAG_DYNAMIC 1
#endif

// The test can further restrict every condition to its own executable.
static DWORD dns_guard_open(HANDLE *handle, UINT64 luid, UINT32 address, const FWPM_FILTER_CONDITION0 *scope) {
    FWPM_SESSION0 session = {.flags=FWPM_SESSION_FLAG_DYNAMIC, .displayData.name=L"Xtrim DNS"};
    HANDLE engine = NULL;
    if (!address || !luid) return ERROR_INVALID_PARAMETER;
    DWORD error = FwpmEngineOpen0(NULL, RPC_C_AUTHN_WINNT, NULL, &session, &engine);
    if (error) return error;
    error = FwpmTransactionBegin0(engine,0);
    if (error) { FwpmEngineClose0(engine); return error; }
    FWPM_SUBLAYER0 sub = {.displayData.name=L"Xtrim exit DNS", .weight=UINT16_MAX};
    if (FAILED(CoCreateGuid(&sub.subLayerKey))) error=ERROR_INVALID_DATA;
    if (!error) error=FwpmSubLayerAdd0(engine,&sub,NULL);
    // Block if either the destination or interface differs. This IPv4 exit
    // has no IPv6 DNS route. Never add a permit overriding another policy.
    const UINT8 protocols[] = {IPPROTO_UDP,IPPROTO_TCP};
    for (size_t i=0; !error && i<sizeof resolver_ports/sizeof *resolver_ports; ++i)
        for (size_t j=0; !error && j<sizeof protocols/sizeof *protocols; ++j) {
        FWPM_FILTER_CONDITION0 rules[4] = {
            {.fieldKey=dns_protocol,.matchType=FWP_MATCH_EQUAL,.conditionValue={.type=FWP_UINT8,.uint8=protocols[j]}},
            {.fieldKey=dns_port,.matchType=FWP_MATCH_EQUAL,.conditionValue={.type=FWP_UINT16,.uint16=resolver_ports[i]}}
        };
        UINT32 n=2;
        if (scope) rules[n++]=*scope;
        FWPM_FILTER0 f = {.displayData.name=L"Xtrim exit DNS",.layerKey=dns_v6,.subLayerKey=sub.subLayerKey,
                         .weight.type=FWP_EMPTY,.action.type=FWP_ACTION_BLOCK,
                         .numFilterConditions=n,.filterCondition=rules};
        error=FwpmFilterAdd0(engine,&f,NULL,NULL);
        f.layerKey=dns_v4;
        f.numFilterConditions=n+1;
        rules[n]=(FWPM_FILTER_CONDITION0){.fieldKey=dns_address,.matchType=FWP_MATCH_NOT_EQUAL,
                                          .conditionValue={.type=FWP_UINT32,.uint32=address}};
        if (!error) error=FwpmFilterAdd0(engine,&f,NULL,NULL);
        rules[n]=(FWPM_FILTER_CONDITION0){.fieldKey=dns_interface,.matchType=FWP_MATCH_NOT_EQUAL,
                                          .conditionValue={.type=FWP_UINT64,.uint64=&luid}};
        if (!error) error=FwpmFilterAdd0(engine,&f,NULL,NULL);
    }
    if (!error) error=FwpmTransactionCommit0(engine);
    if (error) {
        FwpmTransactionAbort0(engine);
        FwpmEngineClose0(engine);
    } else *handle=engine;
    return error;
}
