// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// No system resolver or routes changed. Scope every dynamic filter to this
// test image and use loopback only, including for the negative control.
#include "mesh.h"
#include <netioapi.h>
#include "win_dns.h"

static void require(int yes, const char *msg) {
    if (!yes) { fprintf(stderr,"FAIL %s (error %lu)\n",msg,GetLastError()); exit(1); }
}
static int denied(int family, const char *ip, int kind, int number) {
    SOCKET fd=socket(family,kind,0);
    require(fd!=INVALID_SOCKET,"socket");
    SOCKADDR_INET to={.si_family=family};
    to.Ipv4.sin_port=htons(number);
    int v4=family==AF_INET;
    require(inet_pton(family,ip,v4 ? (void *)&to.Ipv4.sin_addr : (void *)&to.Ipv6.sin6_addr)==1,"address");
    int len=v4 ? sizeof to.Ipv4 : sizeof to.Ipv6;
    SOCKET listener=socket(family,kind,0);
    require(listener!=INVALID_SOCKET && !bind(listener,(SOCKADDR *)&to,len),"bind");
    if(kind==SOCK_STREAM) require(!listen(listener,1),"listen");
    u_long nonblocking=1;
    require(!ioctlsocket(fd,FIONBIO,&nonblocking),"nonblocking");
    if(kind==SOCK_STREAM) connect(fd,(SOCKADDR *)&to,len);
    else sendto(fd,"X",1,0,(SOCKADDR *)&to,len);
    WSAPOLLFD p={.fd=listener,.events=POLLIN};
    int ready=WSAPoll(&p,1,300);
    require(ready>=0,"receiver");
    closesocket(fd);
    closesocket(listener);
    return ready==0;
}
int main(void) {
    WSADATA ws;
    require(!WSAStartup(MAKEWORD(2,2),&ws),"startup");
    WCHAR exe[MAX_PATH];
    FWP_BYTE_BLOB *app=NULL;
    require(GetModuleFileNameW(NULL,exe,MAX_PATH)>0 && !FwpmGetAppIdFromFileName0(exe,&app) && app,"test identity");
    FWPM_FILTER_CONDITION0 only={.fieldKey={0xd78e1e87,0x8644,0x4ea5,{0x94,0x37,0xd8,0x09,0xec,0xef,0xc9,0x71}},
        .matchType=FWP_MATCH_EQUAL,.conditionValue={.type=FWP_BYTE_BLOB_TYPE,.byteBlob=app}};
    DWORD idx;
    NET_LUID loop;
    require(!GetBestInterface(htonl(INADDR_LOOPBACK),&idx) && !ConvertInterfaceIndexToLuid(idx,&loop),"loopback interface");
    // Check the same destinations before the guard so a closed port or
    // unrelated host firewall rule cannot count as a successful denial.
    for(int i=0;i<2;i++) for(int j=0;j<2;j++) {
        int port=i ? 853 : 53, kind=j ? SOCK_STREAM : SOCK_DGRAM;
        require(!denied(AF_INET,"127.0.0.2",kind,port),"IPv4 baseline");
        require(!denied(AF_INET6,"::1",kind,port),"IPv6 baseline");
    }
    HANDLE engine=NULL;
    DWORD rc=dns_guard_open(&engine,loop.Value,INADDR_LOOPBACK,&only);
    if (rc) { fprintf(stderr,"filters: 0x%08lx\n",rc);return 1; }
    for(int i=0;i<2;i++) for(int j=0;j<2;j++) {
        int port=i ? 853 : 53, kind=j ? SOCK_STREAM : SOCK_DGRAM;
        printf("port %d %s\n",port,j ? "TCP" : "UDP");
        require(!denied(AF_INET,"127.0.0.1",kind,port),"exit DNS allowed");
        require(denied(AF_INET,"127.0.0.2",kind,port),"alternate DNS denied");
        require(denied(AF_INET6,"::1",kind,port),"IPv6 DNS denied");
        require(!denied(AF_INET,"127.0.0.2",kind,42153),"other traffic unaffected");
    }
    require(!FwpmEngineClose0(engine),"release guard");
    require(!denied(AF_INET6,"::1",SOCK_DGRAM,53),"IPv6 restored");
    require(!dns_guard_open(&engine,loop.Value+1,INADDR_LOOPBACK,&only),"second guard");
    require(denied(AF_INET,"127.0.0.1",SOCK_DGRAM,53),"wrong interface denied");
    require(!FwpmEngineClose0(engine),"second release");
    require(!denied(AF_INET,"127.0.0.1",SOCK_DGRAM,53),"IPv4 restored");
    FwpmFreeMemory0((void **)&app);
    WSACleanup();
    puts("PASS selected address, interface, both transports and families, release");
}
