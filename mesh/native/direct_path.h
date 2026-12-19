// Submit signed hints to the existing path race. Never send probes to
// off-link private IPv4 addresses. Success requires a fresh pair proof.
static void try_hints(int i) {
    Link *l = links + i;
    const Hints *h = &network->nodes[i].hints;
    for (int f = 0; f < FAMILIES; f++) {
        if (udp[f] < 0 || now < l->paths[f].expires) continue;
        const uint8_t *ip = f ? h->v6 : h->v4;
        uint8_t endpoint[4];
        if (!f) {
            const Card *c = network->nodes + i;
            // A signed directory endpoint joins the same authenticated
            // probe rotation as card hints. It never receives blind payload.
            unsigned slots = 1 + sizeof c->alternate / sizeof c->alternate[0];
            int extra = directory_group(network) &&
                        inet_pton(AF_INET, network->info[i].endpoint, endpoint) == 1;
            unsigned count = slots + extra;
            for (unsigned j = 0; j < count; j++) {
                unsigned k = l->cursor++ % count;
                ip = k == slots ? endpoint : k ? c->alternate[k-1] : h->v4;
                if (usable_v4(ip)) break;
            }
        }
        if (f ? (ip[0] & 0xe0) != 0x20 : !usable_v4(ip)) continue;
        uint8_t candidate[18];
        int n = f ? 16 : 4;
        uint16_t port = htons(HUB_PORT);
        memcpy(candidate, ip, n);
        memcpy(candidate + n, &port, 2);
        advertise(i, f, candidate, 0);
    }
}
