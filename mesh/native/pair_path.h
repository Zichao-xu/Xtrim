// Format 7. A private admission ID only gates discovery. A path or
// knowledge of the directory never suffices to install a tunnel key.
typedef struct {
    uint8_t network[32], initiator[32], responder[32], a[32], b[32];
    uint8_t ephemeral[AXIS_MLKEM_PK_LEN];
} PairOffer;
typedef struct {
    PairOffer offer;
    uint8_t ciphertext[AXIS_MLKEM_CT_LEN];
} PairTranscript;
typedef struct {
    uint8_t value[AXIS_MLKEM_PK_LEN], sig[AXIS_DSA_SIG], proof[32];
} PairFlight;
enum { CHUNK = 1024, PARTS = (sizeof(PairFlight)+CHUNK-1)/CHUNK };
typedef struct {
    uint8_t magic[4], kind, index, id[32], mac[32], data[CHUNK];
} PairFrame;
_Static_assert(sizeof(PairFrame) <= 1232 && PARTS <= 8, "pair flight bounds");
typedef struct {
    uint8_t id[32], incoming[32], received, stage;
    int64_t retry, until, verify;
    PairFlight tx, rx;
    uint8_t sk[AXIS_MLKEM_SK_LEN], key[32], confirm[32];
} PairState;
static PairState *pending[SLOTS];
static uint8_t paired[SLOTS], previous[SLOTS];
// The leader keeps a finished exchange for one lease to repeat a lost confirmation. A request
// from a new start of the peer ends that wait. Requests can be replayed, so each peer may do
// this RESTARTS times in a row and then once per lease. Keys change only when an exchange completes.
enum { RESTARTS = 4 };
static struct { uint8_t instance[16]; int64_t spent; } asked[SLOTS];
int pair_installed(int i) { return previous[i]; }
static int leader(const Policy *p, int a, int b) {
    return strcmp(p->nodes[a].key, p->nodes[b].key) < 0;
}
static void forget_exchange(int i) {
    if (!pending[i]) return;
    axis_wipe(pending[i], sizeof *pending[i]);
    free(pending[i]);
    pending[i] = NULL;
}
void pair_roster(const Policy *p, int me) {
    uint8_t keys[SLOTS][32] = {{0}}, live[SLOTS] = {0};
    for (int i = 0; i < SLOTS; i++) forget_exchange(i);
    for (int i = 0; i < p->count; i++) {
        if (i == me) continue;
        int first = leader(p, me, i);
        const Card *a = p->nodes + (first ? me : i), *b = p->nodes + (first ? i : me);
        axis_hmac(probe_key[i], a->admission, 32, "AXIS discovery v7", 17, b->admission, 32);
        if (network && local_id >= 0 && retained(p, me, network) == local_id) {
            int old = retained(p, i, network);
            if (old >= 0 && paired[old]) {
                memcpy(keys[i], psk[old], 32);
                live[i] = 1;
            }
        }
    }
    memset(asked, 0, sizeof asked); // slots follow roster order
    memcpy(previous, paired, sizeof paired);
    memcpy(paired, live, sizeof live);
    memcpy(psk, keys, sizeof keys);
    axis_wipe(keys, sizeof keys);
}
static void pair_send(int i, int kind, const uint8_t *id, const void *data, size_t len) {
    Link *l = links+i;
    for (size_t off = 0; off < len; off += CHUNK) {
        PairFrame f = {.magic={'A','X','K','7'}, .kind=kind, .index=off/CHUNK};
        if (id) memcpy(f.id, id, 32);
        size_t n = len-off < CHUNK ? len-off : CHUNK;
        memcpy(f.data, (const uint8_t *)data+off, n);
        tag(f.mac, i, (uint8_t *)&f, offsetof(PairFrame,data)+n);
        if (l->active >= 0) send_udp(l->active, &l->paths[l->active].endpoint, &f, offsetof(PairFrame,data)+n);
        else if (l->known && streams->active && streams->peer >= 0) {
            uint8_t msg[32+sizeof f];
            memcpy(msg, members[i].key, 32);
            memcpy(msg+32, &f, offsetof(PairFrame,data)+n);
            queue(streams, 'F', msg, 32+offsetof(PairFrame,data)+n);
        }
    }
}
static void pair_offer(PairOffer *o, int i, const uint8_t *pk) {
    int a = leader(network, local_id, i) ? local_id : i;
    int b = a == i ? local_id : i;
    memcpy(o->network, digest, 32);
    memcpy(o->initiator, members[a].key, 32);
    memcpy(o->responder, members[b].key, 32);
    memcpy(o->a, network->nodes[a].admission, 32);
    memcpy(o->b, network->nodes[b].admission, 32);
    memcpy(o->ephemeral, pk, sizeof o->ephemeral);
}
static PairState *exchange_state(int i) {
    if (!pending[i]) {
        pending[i] = calloc(1, sizeof(PairState));
        CHECK(pending[i], "cannot allocate pair state");
        pending[i]->until = now + LEASE;
    }
    return pending[i];
}
static void pair_tick(int i) {
    Link *l = links+i;
    if (pending[i] && pending[i]->until <= now) forget_exchange(i);
    if ((l->active < 0 && !(l->known && streams->active && streams->peer >= 0)) ||
        (paired[i] && !pending[i])) return;
    PairState *s = exchange_state(i);
    if (now < s->retry || s->stage == 'C') return;
    s->retry = now + INTERVAL;
    if (!s->stage && leader(network, local_id, i)) {
        PairOffer o;
        CHECK(!axis_mlkem_keypair(s->tx.value, s->sk), "pair offer failed");
        pair_offer(&o, i, s->tx.value);
        CHECK(!axis_dsa_sign(s->tx.sig, &o, sizeof o, "AXIS pair offer v7", identity_key->sk), "pair signing failed");
        axis_sha3(s->id, (uint8_t *)&o, sizeof o);
        s->stage = 'O';
    }
    if (s->stage) pair_send(i, s->stage, s->id, &s->tx, sizeof s->tx);
    else if (!paired[i]) pair_send(i, 'N', NULL, instance, 16);
}
static int restarted(int i, const uint8_t *from) {
    if (!memcmp(asked[i].instance, from, 16)) return 0;
    memcpy(asked[i].instance, from, 16);
    if (!pending[i] || pending[i]->stage != 'C') return 0;
    int64_t spent = (asked[i].spent > now ? asked[i].spent : now) + LEASE;
    if (spent > now + RESTARTS * LEASE) return 0;
    asked[i].spent = spent;
    return 1;
}
static void activate(int i, PairState *s) {
    memcpy(psk[i], s->key, 32);
    axis_wipe(s->key, 32);
    enable_pair(i, links[i].hint, paired[i]);
    paired[i] = 1;
    if (links[i].known) candidate_start(i, links[i].boot);
    printf("%s authenticated pair ready\n", network->nodes[i].ip);
}
static void pair_receive(int i, const uint8_t *raw, size_t n) {
    size_t h = offsetof(PairFrame,data);
    if (n < h || n > sizeof(PairFrame) || i == local_id) return;
    PairFrame f;
    memcpy(&f, raw, n);
    memset(f.mac, 0, 32);
    if (!valid_tag(raw+offsetof(PairFrame,mac), i, (uint8_t *)&f, n)) return;
    int first = leader(network, local_id, i);
    PairState *s = pending[i];
    if (f.kind == 'N' && first && n == h+16) {
        if (restarted(i, f.data)) forget_exchange(i);
        exchange_state(i);
        return;
    }
    if (f.kind == 'C' && !first && s && s->stage == 'R' && n == h+32 &&
        !memcmp(s->id, f.id, 32) && !axis_ct_compare(f.data, s->confirm, 32)) {
        activate(i, s);
        forget_exchange(i);
        return;
    }
    if (f.kind != (first ? 'R' : 'O') || f.index >= PARTS) return;
    size_t off = f.index * CHUNK, left = sizeof(PairFlight)-off;
    if (n != h + (left < CHUNK ? left : CHUNK)) return;
    if (first && (!s || !s->stage || memcmp(s->id, f.id, 32))) return;
    if (!s) s = exchange_state(i);
    if (first && s->stage == 'C') {
        if (!f.index) pair_send(i, 'C', s->id, s->confirm, 32);
        return;
    }
    if (now < s->verify || (!first && s->stage && !memcmp(f.id, s->id, 32))) return;
    if (memcmp(f.id, s->incoming, 32)) {
        memcpy(s->incoming, f.id, 32);
        s->received = 0;
    }
    memcpy((uint8_t *)&s->rx+off, f.data, n-h);
    s->received |= 1u << f.index;
    if (s->received != (1u<<PARTS)-1) return;
    s->received = 0;
    s->verify = now + INTERVAL;
    PairTranscript t;
    pair_offer(&t.offer, i, first ? s->tx.value : s->rx.value);
    uint8_t hash[32], ss[32], proof[32];
    axis_sha3(hash, (uint8_t *)&t.offer, sizeof t.offer);
    if (memcmp(hash, f.id, 32)) return;
    const uint8_t *pk = network->nodes[i].auth.pk;
    if (first) {
        memcpy(t.ciphertext, s->rx.value, sizeof t.ciphertext);
        if (axis_dsa_verify(s->rx.sig, &t, sizeof t, "AXIS pair reply v7", pk) ||
            axis_mlkem_decaps(ss, t.ciphertext, s->sk)) return;
    } else {
        if (axis_dsa_verify(s->rx.sig, &t.offer, sizeof t.offer, "AXIS pair offer v7", pk) ||
            axis_mlkem_encaps(t.ciphertext, ss, t.offer.ephemeral)) return;
        memcpy(s->id, f.id, 32);
        memcpy(s->tx.value, t.ciphertext, sizeof t.ciphertext);
        CHECK(!axis_dsa_sign(s->tx.sig, &t, sizeof t, "AXIS pair reply v7", identity_key->sk), "pair signing failed");
    }
    axis_sha3(hash, (uint8_t *)&t, sizeof t);
    axis_hmac(proof, ss, 32, "responder", 9, hash, 32);
    if (first && axis_ct_compare(proof, s->rx.proof, 32)) { axis_wipe(ss, 32); return; }
    axis_hmac(s->confirm, ss, 32, "initiator", 9, hash, 32);
    axis_hmac(s->key, ss, 32, "pair", 4, hash, 32);
    axis_wipe(ss, 32);
    s->until = now + LEASE;
    if (first) {
        axis_wipe(s->sk, sizeof s->sk);
        s->stage = 'C';
        pair_send(i, 'C', s->id, s->confirm, 32);
        activate(i, s);
    } else {
        memcpy(s->tx.proof, proof, 32);
        s->stage = 'R';
        s->retry = 0;
    }
}
