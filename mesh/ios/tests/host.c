// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Linux test harness. Only the NEPacketTunnelFlow boundary is substituted.
#include "flow.h"
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <net/if.h>
#include <linux/if_tun.h>
#include <sys/ioctl.h>
static int settings(const char *ip,const FlowMember *peers,int count,const char *dns) {
    printf("routes %s",ip);
    for (int i=0;i<count;i++) {
        printf(" %s",peers[i].ip);
        if (peers[i].subnet) printf(" %s=%s",peers[i].local?"local":"subnet",peers[i].subnet);
    }
    printf(" dns=%s\n",dns?dns:"off");
    return 1;
}
static void snapshot(const char *ip,const FlowMember *peers,int count,uint64_t rx,uint64_t tx,
                     const char *selected,const char *version) {
    if (count && peers[0].exit) printf("exit %s\n",peers[0].exit);
    if (count) printf("connection %s %d %s\n",peers[0].path,peers[0].active != 0,peers[0].connection);
    if (count) printf("hostname %s\n",peers[0].name);
    for (int i=0;i<count;i++) {
        const char *metrics = flow_exit_metrics(peers+i,selected);
        if (metrics) printf("metrics %s\n",metrics);
    }
    if (selected && count && !peers[0].active)
        printf("waiting %llu %s\n",(unsigned long long)tx,peers[0].internet ? peers[0].internet : "-");
    if (count && peers[0].active) printf("verified %llu %llu\n",(unsigned long long)rx,(unsigned long long)tx);
}
static void stop(int unused) { flow_stop(); }
static const char *choice;
static const uint8_t key[32] = "fixture"; // what a phone keeps in its keychain
static const uint8_t *founder;
static volatile sig_atomic_t withdrawn;
static void withdraw(int unused) { withdrawn = 1; }
static int offer(const char *text) {
    if (text) puts(text);
    return !withdrawn;
}
static int run(const char *home, const char *ticket) {
    int fd=open("/dev/net/tun",O_RDWR);
    struct ifreq req={.ifr_name="flow0",.ifr_flags=IFF_TUN|IFF_NO_PI};
    if (fd<0 || ioctl(fd,TUNSETIFF,&req)) return 2;
    return flow_run((PacketFlow){fd,settings,snapshot,choice,founder},home,ticket);
}
int main(int argc,char **argv) {
    setbuf(stdout,NULL);
    // invite HOME SECONDS... is the second copy of the engine, here a second process.
    // Like the one in a phone, it lives on from one invitation to the next.
    if (argc > 3 && !strcmp(argv[1],"invite")) {
        signal(SIGUSR1,withdraw);
        for (int i=3;i<argc;i++) {
            withdrawn=0;
            int rc=flow_invite(argv[2],key,atoi(argv[i]),offer);
            printf("invitation %s\n",!rc ? "joined" : rc>0 ? "expired" : withdrawn ? "withdrawn" : "failed");
        }
        return 0;
    }
    if (argc == 3 && !strcmp(argv[2],"found")) founder=key;
    else if (argc == 3) choice=argv[2];
    else if (argc != 2) return 2;
    signal(SIGUSR1,stop);
    char ticket[1024]={0};
    if (fgets(ticket,sizeof ticket,stdin)) ticket[strcspn(ticket,"\r\n")]=0;
    if (run(argv[1],*ticket?ticket:NULL)) return 1;
    return run(argv[1],NULL);
}
