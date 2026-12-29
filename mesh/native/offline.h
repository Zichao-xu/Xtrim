// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
static Claim claim_for(const Application *a, const Ticket *t, const uint8_t *serial) {
    Claim c = {.auth=a->auth, .hints=a->hints};
    memcpy(c.network, t->admin, 32);
    memcpy(c.id, a->id, 32);
    memcpy(c.serial, serial, 32);
    return c;
}
static void ready_proof(uint8_t *out, const Ticket *t, const Ready *r) {
    axis_hmac(out, t->secret, 32, "AXIS ready v7", 13, r, offsetof(Ready,proof));
}
static void reserve(Ticket *t, SigningKey *admin) {
    CHECK(!access("redeemer", F_OK), "no online member offering redemption");
    next = b;
    next.p.delegation = (Delegation){0};
    Grant *g = &next.p.delegation.grant;
    read_exact("redeemer", g->delegate, 32, 1);
    int i = designated(&next.p);
    CHECK(i >= 0, "redeemer no longer available");
    randombytes(g->serial, 32);
    memcpy(g->until, t->until, 8);
    assign_ip(g->ip, &b.p);
    PrivateInvite v = {0};
    randombytes(v.seed, 32);
    memcpy(v.serial, g->serial, 32);
    uint8_t sk[AXIS_DSA_SK];
    invitation_key(g->bearer, sk, v.seed);
    axis_wipe(sk, sizeof sk);
    CHECK(!axis_mlkem_encaps(g->ct, t->secret, b.p.nodes[i].auth.kem), "cannot protect grant");
    seal_roster(&next, admin, &b.p);
    unlink("confirmed");
    commit_change(1);
    int64_t end = millis()+2*PATH_LEASE_MS;
    while (access("confirmed", F_OK) && millis()<end && (uint64_t)time(NULL)<expiry(t)) {
#ifdef _WIN32
        Sleep(50);
#else
        usleep(50000);
#endif
    }
    CHECK(!access("confirmed", F_OK) && (uint64_t)time(NULL)<expiry(t),
          "redeemer did not acknowledge reservation; no invitation issued");
    Ready r;
    read_exact("confirmed", &r, sizeof r, 1);
    uint8_t mac[32];
    ready_proof(mac, t, &r);
    CHECK(!axis_ct_compare(mac, r.proof, 32) && !memcmp(r.serial,v.serial,32), "invalid redemption acknowledgement");
    v.ticket = *t;
    v.ticket.magic[3] = '9';
    v.ticket.hints = r.hints;
    memcpy(v.ticket.mapped, r.mapped, 6);
    char text[sizeof v*2+1];
    hex(text, (uint8_t *)&v, sizeof v);
    puts(text);
    axis_wipe(text, sizeof text);
    axis_wipe(&v, sizeof v);
    axis_wipe(t, sizeof *t);
}
static void open_grant(Ticket *t, SigningKey *k) {
    const Grant *g = &b.p.delegation.grant;
    int i = designated(&b.p);
    uint8_t permit[32];
    CHECK(pledged(&b.p) && i >= 0, "no pending reservation");
    read_exact("permit", permit, 32, 1);
    credentials("node.pq", k, 0);
    CHECK(!memcmp(permit,g->serial,32) && !memcmp(&b.p.nodes[i].auth,&k->auth,sizeof k->auth) &&
          !axis_mlkem_decaps(t->secret,g->ct,k->kem), "invalid local redemption permit");
    memcpy(t->until,g->until,8);
    t->magic[3]='9';
}
static int redeem_claim(const Application *a, const Request *r, const Ticket *t, SigningKey *k) {
    next = b;
    Policy *p = &next.p;
    Delegation *d = &p->delegation;
    Claim c = claim_for(a,t,d->grant.serial);
    memcpy(d->proof,r->proof,sizeof d->proof);
    memcpy(d->device,a->sig,sizeof d->device);
    if (!approved(&next,&c) || !memcmp(a->id,(uint8_t[32]){0},32)) return 0;
    Card *card = p->nodes+p->count;
    *card = (Card){.auth=a->auth, .hints=a->hints};
    hex(card->key,a->id,32);
    for (int i=0; i<p->count; i++)
        if (!strcmp(card->key,p->nodes[i].key) ||
            !memcmp(a->auth.pk,p->nodes[i].auth.pk,AXIS_DSA_PK) ||
            !memcmp(a->auth.kem,p->nodes[i].auth.kem,AXIS_MLKEM_PK_LEN)) return 0;
    memcpy(card->admission,d->grant.serial,32);
    memcpy(card->ip,d->grant.ip,16);
    p->info[p->count++] = peer_info(card);
    d->claimed = 1;
    snprintf(p->version,sizeof p->version,"%" PRId64,version(b.p.version)+1);
    // Exclusive spent record first. A lost reply can strand this serial.
    char path[71] = "spent-";
    hex(path+6,d->grant.serial,32);
    CHECK(pledged(&b.p), "grant expired");
    save_exact(path,&c,sizeof c);
    CHECK(!unlink("permit"), "cannot consume permit");
#ifndef _WIN32
    int dir = open(".", O_DIRECTORY|O_RDONLY);
    CHECK(dir>=0 && !fsync(dir) && !close(dir), "cannot sync redemption");
#endif
    CHECK(!axis_dsa_sign(d->receipt,&c,sizeof c,"AXIS redemption v7",k->sk), "cannot issue receipt");
    verify(&next);
    return 1;
}
