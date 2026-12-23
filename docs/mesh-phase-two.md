# Phase two — one invitation and a designated redeemer

**Decision accepted.** No advance device card. The administrator delegates
one redemption to a single online member. If it becomes unreachable, wait
for that member. Never switch redeemers for an outstanding serial. The
administrator can disconnect after the delegate durably accepts the grant.
No public service receives authority. E047 remains unchanged.

## Native client flow

1. Pick an eligible reachable member from authenticated liveness information.
   Sign a grant for a single peer address, binding network, serial, expiry,
   delegate signing identity and admission epoch, and an invitation public
   key. Reserve the address. The delegate receives the grant without the
   invitation private key. Deliver the invitation privately once, including
   the admin pin, unique serial, contact hints, bootstrap secret and signing seed.
   ML-KEM protects the bootstrap secret for the delegate. It authenticates
   the delegate’s acknowledgement and protects admission traffic.
2. The recipient generates its own device identity after issuance. It signs
   the same claim with both its device key and the invitation key derived
   from the seed. The claim binds the network, serial, node ID, public keys and address hints.
   The delegate checks the current grant, expiry and both signatures. It
   commits one decision per serial before signing a receipt. The signed
   grant, claim, signatures and receipt form a membership certificate.
3. Members verify the entire chain against trusted state. Treat the same
   certificate as one membership. Reject unknown, revoked or conflicting
   authorizations. A delivery deadline governs redemption, not membership
   duration. Reconcile certificates in subsequent signed checkpoints.
4. Establish pair secrets on demand in Mesh. Bind fresh ML-KEM-768 and
   mutual ML-DSA-44 signatures to both identities, admission epochs and
   roles. Confirm both directions before installing the 256-bit pair
   secret. Keep the existing E047 device authentication and key confirmation.

## Security boundary

The delegate cannot create a grant or prove possession of the invitation
alone. A copied invitation can win the race. Single redemption depends on
the delegate preserving one decision across restarts. Malicious duplicate
signing, cloned state or storage rollback breaks that guarantee. Partitions
can delay withdrawals. Require current trusted state before restoring a
redeemer. Do not reassign a grant after an ambiguous failure.

The [symbolic model](../mesh/lab/offline.pv) checks a single approved
serial and honest delegate with a leaked invitation. The repeat-signing
control admits conflicting claims. The model assumes ideal signatures
and durable single execution. It does not prove the filesystem, clocks,
bootstrap, KEM pairing, revocation or checkpoint reconciliation.

## Scale and compatibility

New managed networks use format 7. A signed checkpoint occupies 16,304
bytes with one member and 295,604 with 101 (2,793 per member). The directory grows linearly.
Live pairing requires state per reachable peer. Fully connected networks
still have quadratic aggregate cost. The current ceiling is one local
member plus 100 remote driver slots. Revisions retain a fixed 711,563-byte
transport envelope for the existing bounded transfer code. Smaller disk
records therefore do not yet save network bandwidth. Clients read only
format 7 ([D017](https://github.com/Zichao-xu/AXIS/blob/main/docs/kb/decisions/D017-one-way-to-form-a-network.md)); create
networks from earlier formats again. Use matching clients and drivers.

The administrator signs the reservation as part of a checkpoint. A
delegated update may append one peer and advance the revision by one.
Verification reconstructs the signed parent and verifies the three
signatures over the claim. The next administrator checkpoint incorporates
the result. A withdrawal can supersede the reserved revision. Run one
administrator writer and synchronize before editing. A lost response
after local commitment can leave an admitted member without its copy.

Kernel lookup scans through the highest occupied slot seen since reset.
Reset detaches keys without a stack array proportional to the slot count.
See [reproduction](../mesh/lab/README.md#offline-admission-experiments)
and [client instructions](../mesh/native/MANAGED.md#single-invitation-with-the-administrator-offline).
