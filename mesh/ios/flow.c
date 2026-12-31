// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Single owner: the existing Mesh poll loop serializes all device operations.
#include "transport.h"
#include "axis/allowedips.h"
#include "flow.h"
#include "inner.h"
#include "exit_metrics.h"
#include "resolver.h"
#include "capacity.h"
#include "ulink.h"
#include <setjmp.h>
#include <stdatomic.h>
#include <time.h>

static PacketFlow io;
static axis_device dev;
static axis_aip allowed;
static int udp_fd = -1, dirty;
static uint64_t received, reported;
static ExitCheck internet;
static ExitMeter score_meter;
static int selected_member = -1;
static uint32_t selected_dns;
static axis_load gate;
static atomic_int stopped, used;
static jmp_buf failed;
static ulink links[AXIS_KIF_PEERS]; // loss repair (AXIS ulink.h); only this thread uses them
enum { FLOW_WIRE = FLOW_MTU + KL_COST + AXIS_OVERHEAD };
static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

_Noreturn void flow_fail(void) { longjmp(failed, 1); }
static FlowOffer offer; // set in the copy that invites
int flow_stopping(void) { return offer ? !offer(NULL) : atomic_load(&stopped); }
void flow_ticket(const char *text) { offer(text); }
void flow_stop(void) { atomic_store(&stopped, 1); }
void flow_refresh(void) { dirty = 1; }
int flow_poll(struct pollfd *p, int delay) {
    p[0] = (struct pollfd){udp_fd, POLLIN, 0};
    p[1] = (struct pollfd){io.fd, POLLIN, 0};
    uint64_t now = now_ns();
    for (size_t i = 0; i < dev.npeers; i++) {
        if (!links[i].wake) continue;
        uint64_t ms = links[i].wake > now ? (links[i].wake - now) / 1000000 : 0;
        if (ms < (uint64_t)delay) delay = (int)ms;
    }
    return delay;
}
void start_tunnel(const Card *self, const char *priv) {
    CHECK(self && identity_key && !axis_device_init(&dev, identity_key->seed, AXIS_KIF_PEERS), "device initialization");
    struct sockaddr_in addr = {.sin_family=AF_INET, .sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof addr;
    udp_fd = nonblock(socket(AF_INET, SOCK_DGRAM, 0));
    CHECK(udp_fd >= 0 && !bind(udp_fd, (void *)&addr, len) &&
          !getsockname(udp_fd, (void *)&addr, &len), "cannot bind local bridge");
    tunnel_port = addr.sin_port;
    gate = (axis_load){.limit = handshake_capacity() / 2};
}
void routes(const Policy *p, int me, char *priv) {
    start_tunnel(p->nodes + me, priv);
    axis_wipe(priv, 65);
    node_init();
    subnet_routes(p, me);
    dirty = 1;
}
void outer_socket(int fd, int f) {} // the provider's sockets bypass its own tunnel routes

static void rebuild_allowed(void);
void configure_peer(const Card *card, int index, const char *endpoint, int reset, const char *cidr) {
    uint8_t key[32];
    // "-" keeps the pair and its path: only the signed routes change, with the next report.
    if (!strcmp(endpoint,"-") && !reset) { dirty = 1; return; }
    unhex(key, card->key);
    if (reset) {
        size_t i = 0;
        while (i < dev.npeers && (dev.peers[i].removed || memcmp(dev.peers[i].hs.pub, key, 32))) i++;
        CHECK(!axis_device_remove_peer(&dev, i), "peer removal failed");
    }
    if (cidr) {
        struct sockaddr_in addr = {.sin_family=AF_INET, .sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
        unsigned port;
        CHECK(sscanf(endpoint, "127.0.0.1:%u", &port)==1 && port && port<=UINT16_MAX, "invalid bridge");
        addr.sin_port = htons(port);
        axis_endpoint ep = {.len=sizeof addr};
        memcpy(ep.b, &addr, sizeof addr);
        CHECK(axis_device_add_peer(&dev,key,psk[index],&ep), "pair installation failed");
    }
    // Removals may run while Mesh is still replacing the roster.
    if (cidr) rebuild_allowed();
}
static int gateway(void) {
    return io.selected && strlen(io.selected)==64 ? exit_member(network,local_id,io.selected) : -1;
}
// A member owns its address and its signed subnet.
static void allow(int i, axis_dpeer *peer) {
    const char *subnet=network->info[i].subnet;
    CHECK(!axis_aip_add(&allowed,network->nodes[i].ip,peer) &&
          (!strcmp(subnet,"-") || !axis_aip_add(&allowed,subnet,peer)),"invalid member route");
}
static void rebuild_allowed(void) {
    axis_aip_free(&allowed);
    int exit_id=gateway();
    int new_exit=meter_select(&score_meter,exit_id,millis());
    if (new_exit || selected_member != exit_id) internet = (ExitCheck){0};
    selected_member = exit_id;
    selected_dns = exit_id >= 0 ? inet_addr(network->nodes[exit_id].ip) : 0;
    // Reserve even unpaired members. A default route must never own their addresses.
    if (exit_id>=0)
        for (int i=0;i<network->count;i++) allow(i,NULL);
    for (size_t i=0; i<dev.npeers; i++) {
        axis_dpeer *peer = dev.peers+i;
        if (peer->removed) continue;
        int member = lookup(peer->hs.pub);
        CHECK(member>=0 && member!=local_id, "invalid host route");
        allow(member,peer);
        if (member==exit_id)
            CHECK(!axis_aip_add(&allowed,"0.0.0.0/0",peer),"invalid exit route");
    }
}
static void transmit(const axis_endpoint *ep, const void *data, size_t n) {
    struct sockaddr_in addr;
    if (ep->len != sizeof addr) return;
    memcpy(&addr, ep->b, sizeof addr);
    sendto(udp_fd,data,n,0,(void *)&addr,sizeof addr);
}
static void emit(void *unused, const axis_out *out) {
    if (out->len) transmit(&out->to,out->msg,out->len);
}
static void link_run(axis_dpeer *peer) {
    static uint8_t mem[FLOW_BURST][FLOW_WIRE];
    ulink *k = links + (peer - dev.peers);
    axis_buf b[FLOW_BURST];
    size_t n;
    do {
        n = ul_poll(k,now_ns(),mem[0],FLOW_WIRE,b,FLOW_BURST);
        if (!n) return;
        axis_out out;
        axis_keypair *kp = axis_device_tx(&dev,peer,now_ns(),&out);
        emit(NULL,&out);
        if (!kp) continue;
        axis_endpoint primary, secondary;
        if (axis_device_paths(&dev,peer,0,&primary,&secondary)) {
            size_t sealed = axis_seal_batch(kp,b,n);
            for (size_t i=0;i<sealed;i++) transmit(&primary,b[i].data,b[i].len);
        }
        axis_keypair_put(kp);
    } while (n==FLOW_BURST);
}
static void links_run(void) {
    uint64_t now=now_ns();
    for (size_t i=0;i<dev.npeers;i++)
        if (links[i].wake && links[i].wake<=now && !dev.peers[i].removed) link_run(dev.peers+i);
}
static int outgoing_ip(uint8_t *buf, size_t n) {
    axis_dpeer *peer = axis_aip_lookup(&allowed,buf+AXIS_HDR_LEN,n,0);
    if (!peer) return 0;
    axis_out out;
    axis_keypair *kp = axis_device_tx(&dev,peer,now_ns(),&out);
    emit(NULL,&out);
    if (!kp) return 0;
    if (ul_on() && ul_takes(buf+AXIS_HDR_LEN,n)) {
        kl *l = ul_get(links+(peer-dev.peers),peer->hs.pub);
        int ready = l ? kl_ready(l,now_ns()) : 0;
        if (ready<0) link_run(peer);
        if (ready>0) {
            axis_keypair_put(kp);
            kl_put(l,now_ns(),buf+AXIS_HDR_LEN,n); // refused: the queue is full
            link_run(peer);
            return 1;
        }
    }
    axis_buf b = {buf,n,n+AXIS_OVERHEAD};
    axis_endpoint primary, secondary;
    int sent = axis_device_paths(&dev,peer,0,&primary,&secondary) && axis_seal_batch(kp,&b,1);
    if (sent) {
        transmit(&primary,buf,b.len);
    }
    axis_keypair_put(kp);
    return sent;
}

static uint32_t local_ip(void) { return inet_addr(network->nodes[local_id].ip); }
static void put16(uint8_t *p, uint16_t v) { v=htons(v); memcpy(p,&v,2); }
static uint16_t get16(const uint8_t *p) { uint16_t v; memcpy(&v,p,2); return ntohs(v); }

// Both notices and checks must cross the encrypted tunnel. Provider
// sockets bypass the VPN, so an ordinary socket would test the wrong path.
static int inner_udp(struct in_addr dest, uint16_t port, const void *data, size_t n, int check) {
    uint8_t buf[FLOW_MTU+AXIS_OVERHEAD]={0}, *ip=buf+AXIS_HDR_LEN;
    CHECK(n+28<=FLOW_MTU,"oversize membership notice");
    ip[0]=0x45;
    ip[8]=check ? 64 : 1;
    ip[9]=IPPROTO_UDP;
    put16(ip+2,n+28);
    uint32_t src=local_ip();
    memcpy(ip+12,&src,4);
    memcpy(ip+16,&dest,4);
    unsigned sum=0;
    for (int i=0;i<20;i+=2) sum+=get16(ip+i);
    while (sum>>16) sum=(sum&65535)+(sum>>16);
    put16(ip+10,~sum);
    put16(ip+20,SYNC_PORT);
    put16(ip+22,port);
    put16(ip+24,n+8);
    memcpy(ip+28,data,n);
    if (check) {
        axis_dpeer *peer = axis_aip_lookup(&allowed,ip,n+28,0);
        if (!peer || selected_member < 0 || memcmp(peer->hs.pub,members[selected_member].key,32)) return 0;
    }
    return outgoing_ip(buf,n+28);
}
void flow_notice(struct in_addr dest, const void *data, size_t n) {
    inner_udp(dest,SYNC_PORT,data,n,0);
}
static int send_check(Addr *to, const uint8_t *data, size_t n) {
    return inner_udp(to->v4.sin_addr,ntohs(to->v4.sin_port),data,n,1);
}
static int external(const uint8_t *bytes) {
    Addr a = {.v4.sin_family=AF_INET};
    memcpy(ipbytes(&a),bytes,4);
    return public_ipv4(&a);
}
static int internet_request(const uint8_t *ip, size_t n) {
    if (selected_member < 0 || n < 20 || ip[0] >> 4 != 4) return 0;
    if (external(ip+16)) return 1;
    // The selected member is also the resolver. Ignore other LAN traffic.
    return n>=28 && ip[0]==0x45 && ip[9]==IPPROTO_UDP && get16(ip+22)==resolver_ports[0] &&
           !memcmp(ip+16,&selected_dns,4);
}
static const uint8_t *notice_ip;
int flow_read_notice(struct sockaddr_in *from, void *data, size_t cap) {
    size_t n=get16(notice_ip+24)-8;
    if (n>cap) return -1;
    *from=(struct sockaddr_in){.sin_family=AF_INET,.sin_port=htons(SYNC_PORT)};
    memcpy(&from->sin_addr,notice_ip+12,4);
    memcpy(data,notice_ip+28,n);
    return (int)n;
}
static int is_notice(const uint8_t *ip,size_t n) {
    return n>=28 && ip[0]==0x45 && ip[9]==IPPROTO_UDP && !(get16(ip+6)&0x3fff) &&
        get16(ip+20)==SYNC_PORT && get16(ip+22)==SYNC_PORT && get16(ip+24)==n-20;
}
static void incoming_ip(uint8_t *ip,size_t n) {
    uint32_t dst=local_ip();
    if (n<20 || ip[0]>>4!=4 || get16(ip+2)!=n || memcmp(ip+16,&dst,4)) return;
    if (is_notice(ip,n)) {
        notice_ip=ip;
        roster_receive();
        notice_ip=NULL;
    } else {
        if (selected_member >= 0 && external(ip+12)) {
            if (n >= 28 && ip[0]==0x45 && ip[9]==IPPROTO_UDP && !(get16(ip+6)&0x3fff) &&
                get16(ip+22)==SYNC_PORT && get16(ip+24)==n-20) {
                Addr from = {.v4.sin_family=AF_INET};
                memcpy(ipbytes(&from),ip+12,4);
                memcpy(port(&from),ip+20,2);
                exit_response(&internet,now,&from,ip+28,n-28);
                return;
            }
            // A real return packet authenticated by the selected exit
            // supersedes observer traffic. ICMP errors prove no such thing.
            if (ip[9]==IPPROTO_TCP || ip[9]==IPPROTO_UDP) exit_success(&internet,now);
        }
        if (write(io.fd,ip,n)==(ssize_t)n) received+=n;
    }
}

// What a link hands up. A roster notice may remove the very peer whose link is
// at work, so notices wait until it is done; a lost one is sent again.
static struct { size_t n; uint8_t ip[FLOW_MTU]; } notices[4];
static int notice_count;
static void link_packet(void *ctx,const uint8_t *ip,uint32_t len) {
    if (len<20 || len>FLOW_MTU || axis_aip_lookup(&allowed,ip,len,1)!=ctx) return;
    if (!is_notice(ip,len)) incoming_ip((uint8_t *)(uintptr_t)ip,len);
    else if (notice_count<(int)(sizeof notices/sizeof *notices)) {
        notices[notice_count].n=len;
        memcpy(notices[notice_count++].ip,ip,len);
    }
}

static void incoming_wire(uint8_t *buf,size_t n,axis_endpoint *from) {
    uint64_t t=now_ns();
    axis_out out={0};
    uint32_t index;
    if (axis_msg_type(buf,n)!=AXIS_MSG_DATA) {
        int rc;
        axis_device_control(&dev,t,under_load(&gate,t),buf,n,from,&out,&rc);
        emit(NULL,&out);
        return;
    }
    if (axis_peek_index(buf,n,&index)) return;
    axis_dpeer *peer;
    axis_keypair *kp=axis_device_rx(&dev,index,t,&peer);
    if (!kp) {
        axis_device_unknown(&dev,index,from,t,&out);
        emit(NULL,&out);
        return;
    }
    axis_buf b={buf,n,n};
    uint8_t status,*ip=buf+AXIS_HDR_LEN;
    int deliver_ip=0;
    if (axis_open_batch(kp,&b,1,&status) && status==AXIS_OK && ul_frame(ip,b.len)) {
        axis_device_rx_ok(&dev,peer,kp,buf[15] ? NULL : from,t,1);
        kl *l=ul_get(links+(peer-dev.peers),peer->hs.pub);
        if (l) kl_rx(l,t,ip,b.len,link_packet,peer), link_run(peer);
    } else if (status==AXIS_OK) {
        int frame=axis_is_frame(ip,b.len);
        if (frame || !b.len || axis_aip_lookup(&allowed,ip,b.len,1)==peer) {
            if (frame) axis_device_frame(&dev,peer,kp,ip,b.len,from,t,&out);
            axis_device_rx_ok(&dev,peer,kp,frame || buf[15] ? NULL : from,t,!frame && b.len);
            emit(NULL,&out);
            deliver_ip=!frame && b.len;
        }
    }
    axis_keypair_put(kp);
    if (deliver_ip) incoming_ip(ip,b.len); // sync may remove peers
    while (notice_count) notice_count--, incoming_ip(notices[notice_count].ip,notices[notice_count].n);
}

static void report(void) {
    FlowMember list[SLOTS]={0};
    char metrics[SCORE_JSON];
    int n=0;
    uint64_t t=now_ns();
    if (dirty) rebuild_allowed();
    const char *self=network->nodes[local_id].ip;
    for (int i=0;i<network->count;i++) {
        if (i==local_id) continue;
        FlowMember *m=list+n++;
        m->ip=network->nodes[i].ip;
        m->name=member_name(i);
        int path = member_path(i);
        m->path = path_label(path);
        m->connection = connection_label(path,connect_local_network(),1);
        if (!strcmp(network->info[i].role,"exit")) m->exit=network->nodes[i].key;
        if (strcmp(network->info[i].subnet,"-")) {
            m->subnet=network->info[i].subnet;
            m->local=!subnet_routed(m->subnet);
        }
        for (size_t j=0;j<dev.npeers;j++) {
            axis_dpeer *p=dev.peers+j;
            if (!p->removed && p->cur && p->last_rx_data_ns &&
                t-p->last_rx_data_ns < PATH_LEASE_MS*1000000ULL && !memcmp(p->hs.pub,members[i].key,32))
                m->active=flow_latency(i);
        }
        if (i == selected_member) {
            m->internet = internet_label(m->active && !strcmp(m->connection,"connected")
                                         ? internet.state : INTERNET_UNKNOWN);
            ExitView view = meter_view(&score_meter);
            if (meter_json(metrics,sizeof metrics,&view)) m->exit_metrics=metrics;
        }
    }
    if (dirty) {
        int id=selected_member;
        // Keep the default route captured after revocation, without an AXIS next hop.
        const char *dns=id>=0 ? network->nodes[id].ip : io.selected ? self : NULL;
        CHECK(io.routes(self,list,n,dns),"route update failed");
    }
    dirty=0;
    io.status(self,list,n,received,flow_sent,io.selected,AXIS_BUILD);
    reported=t;
}
int running(void) {
    if (flow_stopping()) return 0;
    if (selected_member >= 0 && !dirty) {
        int path = member_path(selected_member);
        exit_check(&internet,now,path == PATH_DIRECT || path == PATH_RELAY ?
                   member_seen(selected_member) : 0,send_check);
        meter_sample(&score_meter,now,connect_local_network(),path,&internet);
    }
    if (dirty || now_ns()-reported>=1000000000) report();
    axis_device_tick(&dev,now_ns(),emit,NULL);
    links_run();
    for (int i=0;i<FLOW_BURST && !dirty;i++) {
        uint8_t buf[FLOW_WIRE+1];
        axis_endpoint from={0};
        socklen_t len=sizeof from.b;
        ssize_t n=recvfrom(udp_fd,buf,sizeof buf,0,(void *)from.b,&len);
        int empty=n<0;
        if (n>0 && n<sizeof buf && len==sizeof(struct sockaddr_in)) {
            from.len=len;
            incoming_wire(buf,n,&from);
        }
        if (dirty) break;
        uint8_t *ip=buf+AXIS_HDR_LEN;
        n=read(io.fd,ip,FLOW_MTU+1);
        if (n<0 && empty) break;
        // The provider exclusively binds the Mesh UDP port. A route change
        // must never feed its own outer datagrams back into the tunnel.
        if (udp[0]>=0 && n>=28 && ip[0]==0x45 && ip[9]==IPPROTO_UDP &&
            !(get16(ip+6)&0x1fff) && get16(ip+20)==HUB_PORT) continue;
        if (n>0 && n<=FLOW_MTU) {
            if (io.selected && alternate_dns(ip,n,selected_dns)) continue;
            if (!internet.demand && !internet.round && now>=internet.next && internet_request(ip,n)) {
                internet.demand=1;
                internet.next=now+RETRY_MS; // give the application reply first chance
            }
            outgoing_ip(buf,n);
        }
    }
    return 1;
}
int flow_run(PacketFlow callbacks,const char *home,const char *invitation) {
    if (atomic_exchange(&used,1)) { close(callbacks.fd); return -1; }
    io=callbacks;
    if (!setjmp(failed)) {
        CHECK(!chdir(home) && nonblock(io.fd)>=0,"private home unavailable");
        flow_member(invitation,io.founder);
    }
    meter_close(&score_meter,millis());
    flow_node_close();
    flow_transport_close();
    axis_device_free(&dev);
    for (int i=0;i<AXIS_KIF_PEERS;i++) free(links[i].l), links[i]=(ulink){0};
    axis_aip_free(&allowed);
    axis_wipe(psk,sizeof psk);
    if (udp_fd>=0) close(udp_fd);
    close(io.fd);
    udp_fd = -1;
    received = reported = dirty = 0;
    internet = (ExitCheck){0};
    selected_member = -1;
    selected_dns = 0;
    int rc = atomic_exchange(&stopped,0) ? 0 : -1;
    atomic_store(&used,0);
    return rc;
}
int flow_invite(const char *home,const uint8_t key[32],int seconds,FlowOffer callback) {
    if (atomic_exchange(&used,1)) return -1;
    time_t start=time(NULL);
    volatile int rc=-1;
    offer=callback;
    if (!setjmp(failed)) {
        CHECK(!chdir(home),"private home unavailable");
        flow_admit(key,seconds);
        rc=0;
    } else if (time(NULL)-start>=seconds) rc=1;
    flow_admit_close();
    offer=NULL;
    atomic_store(&used,0);
    return rc;
}
