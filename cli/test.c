// Exercise production parsing without a privileged local status socket.
#define main axis_entry
#include "main.c"
#undef main
int axis_main(int argc, char **argv) { return !argc || !argv; }
int mesh_main(int argc, char **argv) { return !argc || !argv; } // both have their own tests
#include <assert.h>
#define KEY "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define END "errno=0\n\n"
#define PORT "listen_port=42100\n"
#define LOCAL "local_public_key=" KEY "\n"
#define PEER "public_key=" KEY "\n"

static int reply_ok(const char *s) {
    Tunnel t = {.raw = copy(s)};
    int ok = parse(&t);
    clear_peers(&t);
    free(t.raw);
    return ok;
}
int main(void) {
    Tunnel t = {.raw =
                    copy(PORT LOCAL PEER
                         "allowed_ip=192.0.2.1/32\nallowed_ip=2001:db8::/64\nrx_bytes=1024\ntx_bytes=512\n"
                         "path_endpoint=[::1]:1\npath_state=up\npath_rtt_usec=1210\n"
                         "path_endpoint=127.0.0.1:1\npath_state=down\n" PEER END)};
    assert(parse(&t) && t.np == 2 && t.port == 42100);
    Peer *p = t.peers;
    assert(p->na == 2 && p->np == 2 && p->rx == 1024 && p->tx == 512 && p->paths[0].rtt == 1210 &&
           p[1].rx == 0);
    clear_peers(&t);
    free(t.raw);
    const char *bad_replies[] = {PORT "errno=0\n",
                                 PORT "errno=1\n\n",
                                 PORT PEER "path_state=up\n" END,
                                 PORT PEER "rx_bytes=-1\n" END,
                                 PORT PEER "tx_bytes=18446744073709551616\n" END,
                                 PORT PEER "endpoint=\033[2J\n" END,
                                 LOCAL PORT END,
                                 PORT LOCAL LOCAL END,
                                 PORT PEER LOCAL END,
                                 PORT "local_public_key=x\n" END,
                                 PORT PORT END,
                                 PORT "public_key=x\n" END};
    for (size_t i = 0; i < lenof(bad_replies); i++)
        assert(!reply_ok(bad_replies[i]));
    assert(!name_ok("../bad") && !name_ok("-option") && name_ok("axis.0"));
    Prefix a, b;
    assert(prefix("192.0.2.9/24", &a) && prefix("192.0.2.0/24", &b) && !memcmp(&a, &b, sizeof a));
    assert(!prefix("192.0.2.1/33", &a) && !prefix("::1/128\n", &a));
    char h[256], s[6], hex[65];
    assert(endpoint("[::1]:65535", h, s) && eq(h, "::1") && eq(s, "65535"));
    assert(!endpoint("x:0", h, s) && !endpoint("host:1\n", h, s) && !endpoint("x:65536", h, s));
    assert(pubhex("qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqo=", hex) && eq(hex, KEY));
    assert(!pubhex("bad", hex));
    for (size_t i = 0; i < lenof(menu); i++) {
        const Action *m = menu + i;
        for (size_t j = 0; j < i; j++)
            assert(menu[j].key != m->key && !eq(menu[j].command, m->command));
        if (strchr("uxrfa zeIgGPNHSLB", m->key))
            assert(strchr(m->flags, '!'));
    }
    puts("Client parser, profiles and menu checks passed");
}
