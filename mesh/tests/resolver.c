// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "resolver.h"

_Noreturn void net_fail(const char *why) { fputs(why, stderr); abort(); }

int main(void) {
    uint8_t packet[64]={0x45}, address[4]={10,1,2,3};
    uint32_t resolver;
    memcpy(&resolver,address,4);
    for (int ihl=5;ihl<=15;ihl++) for (int tcp=0;tcp<2;tcp++) {
        packet[0]=0x40|ihl;
        packet[9]=tcp ? 6 : 17;
        int offset=ihl*4;
        const int ports[]={53,853,443,80,42153};
        for (int i=0;i<5;i++) {
            packet[offset+2]=ports[i]>>8;
            packet[offset+3]=ports[i]&255;
            memcpy(packet+16,address,4);
            assert(!alternate_dns(packet,sizeof packet,resolver));
            assert(alternate_dns(packet,sizeof packet,0)==(i<2));
            packet[19]++;
            assert(alternate_dns(packet,sizeof packet,resolver)==(i<2));
            assert(!alternate_dns(packet,offset+3,resolver));
            packet[7]=1;
            assert(!alternate_dns(packet,sizeof packet,resolver));
            packet[7]=0;
        }
    }
    puts("Exit DNS: both mobile hosts, UDP/TCP, alternate server, revocation, other ports and IPv4 options passed");
}
