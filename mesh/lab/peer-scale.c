// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Host-side cost of expanding only the peer table. No production override.
#include <assert.h>
#include <stdio.h>
#include <time.h>
#include "axis/crypto.h"
#include "axis_kif.h"
#ifdef TEST_REMOTES
#undef AXIS_KIF_PEERS
#define AXIS_KIF_PEERS TEST_REMOTES
#endif
#include "../../axis/platform/kernel/kcore.c"
#ifdef NDEBUG
#error Assertions required
#endif

static kc table;
static axis_keypair remote[KC_PEERS];
int main(void) {
    enum { samples = 100000 };
    for (unsigned i = 0; i < KC_PEERS; i++) {
        axis_kif_peer p = {.peer = i, .naip = 1};
        uint32_t addr = kc_bswap32(0x0a000001 + i);
        p.aip[0].family = 4;
        p.aip[0].cidr = 32;
        memcpy(p.aip[0].addr, &addr, 4);
        assert(!set_peer(&table, &p));
        axis_kif_key key = {.peer = i, .local_index = i+1, .remote_index = i+1};
        assert(!axis_randombytes(key.tx, 32) && !axis_randombytes(key.rx, 32));
        assert(!axis_keypair_init(remote+i, key.rx, key.tx, i+1, i+1, 0));
        assert(!add_key(&table, &key));
    }
    assert(set_peer(&table, &(axis_kif_peer){.peer = KC_PEERS}) == -KC_EINVAL);
    clock_t begin = clock();
    for (unsigned j = 0; j < samples; j++) {
        int i = j % KC_PEERS;
        uint32_t addr = kc_bswap32(0x0a000001 + i);
        assert(kc_peer_of(&table, addr) == i);
        uint8_t buf[AXIS_OVERHEAD+64] = {0};
        buf[AXIS_HDR_LEN] = 0x45;
        buf[AXIS_HDR_LEN+3] = 64;
        memcpy(buf+AXIS_HDR_LEN+12, &addr, 4);
        axis_buf packet = {buf, 64, sizeof buf};
        assert(axis_seal_batch(remote+i, &packet, 1) == 1);
        kc_rx r = {.w = buf, .len = packet.len};
        kc_open(&table, 0, &r, 1);
        assert(r.verdict == KC_RX_DELIVER && r.pl == 64);
    }
    double ns = (clock()-begin)*1e9/CLOCKS_PER_SEC/samples;
    for (int i = 0; i < KC_PEERS; i++) {
        assert(table.peer[i].rx_data >= samples/KC_PEERS);
        axis_keypair_wipe(remote+i);
    }
    kc_reset(&table);
    assert(kc_peer_of(&table, kc_bswap32(0x0a000001)) == -1);
    printf("%d remotes, %d delivered, %.1f ns/route+seal+open, %zu table+key bytes\n",
           KC_PEERS, samples, ns, sizeof table + KC_PEERS*kp_size(1));
}
