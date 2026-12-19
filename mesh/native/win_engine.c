// The supervisor and the existing Windows engine share a process. One
// synchronous request at a time, consumed between packets by the I/O owner.
#define main axis_tun_main
#include "../../core/tools/axis-tun-win.c"
#undef main
#include "mesh.h"
_Static_assert(TUN_PEERS >= SLOTS - 1, "managed capacity");
#include "live.h"

static conf config;
static int started;
static axis_aip kernel_table;
static HANDLE thread, ready, pending, done;
static struct {
    uint8_t pub[32];
    const uint8_t *key;
    axis_endpoint *endpoint;
    char *routes;
    int error;
} edit;
static void drain(km *k, axis_aip *table, int port) {
    if (!started) {
        started = 1;
        if (!g_naddr) { SetEvent(g_stop); return; }
        axis_wipe(config.priv, sizeof config.priv);
        tunnel_port = htons(port);
        SetEvent(ready);
    }
    if (WaitForSingleObject(pending, 0) != WAIT_OBJECT_0) return;
    Live live = {k->dev, &k->npeers, k->aips, table ? table : &kernel_table, table ? NULL : k, k->ptx, k->prx};
    edit.error = live_edit(&live, edit.pub, edit.endpoint, edit.routes, edit.key);
    SetEvent(done);
}
static DWORD WINAPI serve(void *unused) { return run("axis-mesh"); }
HANDLE win_launch(const Card *self, const char *priv, const char *user, NET_LUID *adapter) {
    config.kernel = PATH_AUTO;
    if (user && leave_kernel_named(&config, user)) return NULL;
    config.table_off = config.dup = config.naddr = 1;
    config.port = 42100;
    unhex(config.priv, priv);
    snprintf(config.addr[0], sizeof config.addr[0], "%s/32", self->ip);
    managed = &config;
    managed_poll = drain;
    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    pending = CreateEventW(NULL, FALSE, FALSE, NULL);
    done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!g_stop || !ready || !pending || !done) return NULL;
    thread = CreateThread(NULL, 0, serve, NULL, 0, NULL);
    HANDLE events[] = {thread, ready};
    if (!thread || WaitForMultipleObjects(2, events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) return NULL;
    *adapter = g_luid;
    return thread;
}
void win_stop(void) {
    SetEvent(g_stop);
    WaitForSingleObject(thread, INFINITE);
    axis_aip_free(&kernel_table);
}
int win_edit(const Card *card, const char *endpoint, const char *routes, const uint8_t *secret) {
    axis_endpoint ep = {0};
    edit.endpoint = NULL;
    if (routes && strcmp(endpoint, "-")) {
        struct sockaddr_in6 sa;
        if (resolve(endpoint, &sa)) return 0;
        ep.len = sizeof sa;
        memcpy(ep.b, &sa, sizeof sa);
        edit.endpoint = &ep;
    }
    unhex(edit.pub, card->key);
    edit.routes = (char *)routes;
    edit.key = secret;
    HANDLE events[] = {thread, done};
    return SetEvent(pending) && WaitForMultipleObjects(2, events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1 && !edit.error;
}
