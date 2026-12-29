// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// First-contact experiment. Sign the ephemeral offer and the entire reply.
// The lab supplies a verified current member and a verified certificate.
typedef struct {
    Claim member;
    uint8_t remote[32], remote_epoch[32], ephemeral[AXIS_MLKEM_PK_LEN];
} Offer;
typedef struct {
    Offer offer;
    uint8_t ciphertext[AXIS_MLKEM_CT_LEN];
} Transcript;

#include "axis/device.h"
static void exchange(const SigningKey *a, const SigningKey *b, uint8_t pair[2][32]) {
    axis_device d[2];
    axis_dpeer *p[2];
    axis_endpoint ep = {.len = 1, .b = {1}};
    axis_out x, y;
    int rc;
    uint8_t status;
    assert(!axis_device_init(&d[0], a->seed, 1) && !axis_device_init(&d[1], b->seed, 1));
    for (int i = 0; i < 2; i++) {
        p[i] = axis_device_add_peer(&d[i], d[1-i].id.pub, pair[i], &ep);
        assert(p[i]);
    }
    assert(!axis_device_tx(&d[0], p[0], 1, &x) && x.len == AXIS_HS1_LEN);
    axis_device_control(&d[1], 1, 0, x.msg, x.len, &ep, &y, &rc);
    assert(!rc && y.len == AXIS_HS2_LEN);
    axis_device_control(&d[0], 1, 0, y.msg, y.len, &ep, &x, &rc);
    assert(!rc && x.len == AXIS_HS3_LEN);
    assert(axis_device_control(&d[1], 1, 0, x.msg, x.len, &ep, &y, &rc) == p[1]);
    axis_buf confirm = {y.msg, (uint32_t)y.len, sizeof y.msg};
    assert(axis_open_batch(&p[0]->next->kp, &confirm, 1, &status) == 1);
    axis_device_rx_ok(&d[0], p[0], &p[0]->next->kp, &ep, 2, 0);
    for (int i = 0; i < 2; i++) {
        uint8_t buffer[AXIS_OVERHEAD + 1024], expected[1024];
        randombytes(expected, sizeof expected);
        axis_buf packet = {buffer, sizeof expected, sizeof buffer};
        memcpy(buffer + AXIS_HDR_LEN, expected, sizeof expected);
        axis_keypair *tx = axis_device_tx(&d[i], p[i], 3, &x);
        assert(tx && axis_seal_batch(tx, &packet, 1) == 1);
        axis_keypair_put(tx);
        uint32_t index;
        memcpy(&index, buffer + 4, sizeof index);
        axis_dpeer *sender;
        axis_keypair *rx = axis_device_rx(&d[1-i], index, 3, &sender);
        assert(rx && sender == p[1-i] && axis_open_batch(rx, &packet, 1, &status) == 1);
        assert(packet.len == sizeof expected && !memcmp(buffer + AXIS_HDR_LEN, expected, sizeof expected));
        axis_keypair_put(rx);
        if (i == 1) {
            assert(!axis_device_remove_peer(&d[0], 0));
            assert(!axis_device_rx(&d[0], index, 4, &sender));
        }
    }
    for (int i = 0; i < 2; i++) axis_device_free(&d[i]);
}
static void pair_test(const Certificate *c, const SigningKey *member, const SigningKey *remote, const Entry *entry) {
    Transcript t = {.offer.member = c->app.claim};
    uint8_t sk[AXIS_MLKEM_SK_LEN], ss[2][32], pair[2][32], digest[32], proof[2][32];
    Signature sig;
    const char offer[] = "AXIS lab offer", reply[] = "AXIS lab reply";
    memcpy(t.offer.remote, entry->node, 32);
    memcpy(t.offer.remote_epoch, entry->epoch, 32);
    assert(!axis_mlkem_keypair(t.offer.ephemeral, sk));
    assert(!axis_dsa_sign(sig, &t.offer, sizeof t.offer, offer, member->sk));
    assert(!axis_dsa_verify(sig, &t.offer, sizeof t.offer, offer, c->app.claim.pk));
    assert(!axis_mlkem_encaps(t.ciphertext, ss[1], t.offer.ephemeral));
    assert(!axis_dsa_sign(sig, &t, sizeof t, reply, remote->sk));
    t.offer.remote_epoch[0] ^= 1;
    assert(axis_dsa_verify(sig, &t, sizeof t, reply, entry->pk));
    t.offer.remote_epoch[0] ^= 1;
    assert(!axis_dsa_verify(sig, &t, sizeof t, reply, entry->pk));
    assert(!axis_mlkem_decaps(ss[0], t.ciphertext, sk));
    axis_wipe(sk, sizeof sk);
    axis_sha3(digest, (const uint8_t *)&t, sizeof t);
    for (int i = 0; i < 2; i++) {
        axis_hmac(pair[i], ss[i], 32, "pair", 4, digest, 32);
        for (int j = 0; j < 2; j++)
            axis_hmac(proof[j], ss[j], 32, i ? "responder" : "initiator", 9, digest, 32);
        assert(!axis_ct_compare(proof[0], proof[1], 32));
    }
    axis_wipe(ss, sizeof ss);
    exchange(member, remote, pair);
    axis_wipe(pair, sizeof pair);
}
