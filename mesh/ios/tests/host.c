// Linux test harness. Only the NEPacketTunnelFlow boundary is substituted.
#include "flow.h"
#include <stdio.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <net/if.h>
#include <linux/if_tun.h>
#include <sys/ioctl.h>
static int settings(const char *ip,const char **peers,int count,const char *dns) {
    printf("routes %s",ip);
    for (int i=0;i<count;i++) printf(" %s",peers[i]);
    printf(" dns=%s\n",dns?dns:"off");
    return 1;
}
static void snapshot(const char *ip,const char **peers,const char **names,const int *active,
                     int count,uint64_t rx,uint64_t tx,const char **exits,const char *selected,const char *version) {
    if (count && exits[0]) printf("exit %s\n",exits[0]);
    if (count) printf("hostname %s\n",names[0]);
    if (selected && count && !active[0]) printf("waiting %llu\n",(unsigned long long)tx);
    if (count && active[0]) printf("verified %llu %llu\n",(unsigned long long)rx,(unsigned long long)tx);
}
static void stop(int unused) { flow_stop(); }
static const char *choice;
static int run(const char *home, const char *ticket) {
    int fd=open("/dev/net/tun",O_RDWR);
    struct ifreq req={.ifr_name="flow0",.ifr_flags=IFF_TUN|IFF_NO_PI};
    if (fd<0 || ioctl(fd,TUNSETIFF,&req)) return 2;
    return flow_run((PacketFlow){fd,settings,snapshot,choice},home,ticket);
}
int main(int argc,char **argv) {
    if (argc == 3) choice=argv[2]; else if (argc != 2) return 2;
    setbuf(stdout,NULL);
    signal(SIGUSR1,stop);
    char ticket[1024]={0};
    if (fgets(ticket,sizeof ticket,stdin)) ticket[strcspn(ticket,"\r\n")]=0;
    if (run(argv[1],*ticket?ticket:NULL)) return 1;
    return run(argv[1],NULL);
}
