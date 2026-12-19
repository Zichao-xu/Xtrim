# Managed Mesh preview

New networks use format 7. Existing format 6 networks keep their original enrollment and keys. AXIS E047 and its
vectors are unchanged. Use matching clients for all members. Formats 4
and 5 retain their original envelope, KDF and routing behavior.

## Member hostnames

Format 7 peers share the system hostname on existing authenticated
heartbeats inside the member tunnel. Both sides advertise support with
block index one on V, S and I notices before including a name. Older
peers receive header-only notices. No public lookup or DNS entry is used.

Xtrim displays the live name and falls back to the roster when none is
available. Hostnames are self-reported labels, never identities or exit
permissions. Only ASCII letters, digits, dots, underscores and hyphens
fit this display field, up to 63 bytes. Renames propagate automatically.
The in-memory labels reset on a roster change or tunnel restart.

## Exit authorization

Use matching builds on all nodes. On the administrator, grant an existing
format 7 member the exit role and a reachable fallback IPv4 endpoint.
Use the member address first. The second address is outside the tunnel.
This replaces the fallback. Turning the role off also clears the fallback.
Format 7 uses this address for authenticated path discovery only. A lost
path no longer sends payloads directly to the static engine port.
Finish outstanding delegated invitations first.

```sh
axis mesh --home ./alice set-exit 10.77.0.1 192.0.2.1
axis mesh --home ./alice set-exit 10.77.0.1 off
```

The existing signed roster distributes the change. Offline clients enforce
it after sync. The gateway owner must separately configure forwarding,
return routing or NAT, and TCP/UDP DNS on the member address at port 53.
Restrict forwarding and DNS to trusted clients. The phone user must select
the exit explicitly. The gateway can inspect forwarded traffic and DNS.
Desktop automatic paths still require independent outer route protection
before they can consume a default route.

On an owner-enabled OpenWrt gateway, AXIS synchronizes its IPv4 WAN
UDP rule at service start using the signed format. Formats 6 and 7
use the Mesh listener. Formats 4 and 5 use the static engine listener.
This rule opens neither DNS nor management services.

## Run

`axis create`, `axis invite` and `axis join` run these steps with the default
home and install the background service ([client guide](../../app/README.md#form-a-network)).
The commands below keep explicit homes for tests and several networks on one device.

Use a private state directory for each device. Run with tunnel privileges.
On Windows use an elevated terminal and the bundled client. On Unix use
the same owner for every command. Run these commands on the creating device.

```sh
axis mesh --home ./alice create
axis mesh --home ./alice connect
```

In a second terminal on that device, choose an invitation lifetime in
seconds. This example gives the recipient five minutes.

```sh
axis mesh --home ./alice invite 300
```

Send the single printed hex line privately. Keep the inviter online.
On the new device, paste the line at the prompt.

```sh
axis mesh --home ./bob accept
```

Acceptance generates a device identity, checks the administrator pin
and signed enrollment and saves the roster. Start the tunnel with
`axis mesh --home ./bob connect`. A joined device may still lack a
verified path. Check actual application traffic.
`peers` lists signed membership only. To withdraw a member use
`axis mesh --home ./alice revoke MEMBER_IP`. Offline members enforce the
withdrawal only after receiving a newer roster. A disconnected subgroup
can retain stale permissions.

For relay consent, a member can start its own connection with
`--share-relay`. Clients discover the offer over an existing authenticated
tunnel and use the existing member relay. Internet discovery is off by default.
All members need direct or relayed reachability to exchange changes.
Use one administrator writer at a time. There is no distributed fork
resolution. `create OUTPUT` also exports the first roster; that copy does not track later revisions.

## Single invitation with the administrator offline

After initial setup, a trusted member can opt in on its own device with
`axis mesh --home ./bob connect --redeem`. This is independent of relay
consent. Keep that member running. While connected, the administrator
can then run `axis mesh --home ./alice invite-offline 300`. Wait for the
single invitation line. The administrator may disconnect as soon as it
appears. The new member uses the same `accept` command as above. No
identity card or second exchange with the administrator is needed.

Ordinary `invite` also uses an available redeemer automatically. Without
one it waits online for the recipient. Use `invite-offline` to require a
confirmed reservation. The first member cannot delegate to itself.
Allow one outstanding reservation at a time. Keep the ticket private.
A copy can be used first. If the designated member goes offline, restart
it with the same home and flag before expiry. Preserve its full state,
including spent records. Never duplicate or restore a stale redeemer.
After ambiguous failure check membership before issuing a new ticket.
Expiry ends the redemption window. Admitted members remain until withdrawn.

## Authority and exposure

The random admin credential is saved in `admin.vault`. Protect a private
backup separately. Use a strong unique passphrase. The portable Argon2id
build uses 64 MiB, three passes and one lane. AES-256-GCM protects the
vault. Signing and admission unlock for one operation. An invitation
for direct admission stops working when its issuing process exits. A delegated ticket survives administrator shutdown.
For scripts supply a newline-terminated secret on standard input. A
legacy sign operation can import an existing plaintext `admin.pq`.
The old file remains sensitive until its owner retires it.

On a member with an up-to-date roster, even while connected, run
`axis mesh --home ./bob recover /private/admin.vault`.
A separate, idle admin home also needs a current signed network directory
as the last argument. Recovery checks correspondence to the supplied
roster. It cannot establish global freshness. It never copies a member
identity. A separate administrator still needs to deliver signed updates
to a connected member.

A private invitation pins the admin fingerprint and carries a random
one-time secret and address hints. Direct admission opens UDP and TCP
on the discovery port and races eligible IPv4 and IPv6 addresses. A
private IPv4 address is eligible only on a matching local subnet.
External discovery and signaling are disabled by default.

An updated recipient starts UDP checks while dialing TCP. It gives UDP
one normal probe interval (350 ms) before using a ready stream. Direct
TCP remains available for older clients. A volunteer in an assisted
ticket can carry a request if direct contact fails. Without a return channel, two closed inbound filters can still prevent admission.

The UDP probe uses the ticket secret to authenticate a random request
salt. The inviter returns a cookie tied to the source IP, port and salt.
The application and signed roster use the same encrypted envelopes as
TCP. Each datagram authenticates its kind, index, salt, cookie and body.
The largest datagram payload is 1123 bytes. The recipient pulls missing
1024-byte roster blocks with a four-block window. There is no separate
UDP membership authority. The first valid application consumes the
invitation. If delivery is unconfirmed, check membership before retrying.
A delivery acknowledgement confirms receipt of the encrypted response.
The recipient still checks the administrator, signature and member key.

Each admission has a fresh random ID. In format 7 the administrator signs
a directory with up to 101 members. Members authenticate fresh ML-KEM
exchanges using their device signing keys and confirm both sides before
installing a pair key. Discovery hints alone cannot establish a pair.
See the [design and limits](../../docs/mesh-phase-two.md).

In format 6 the administrator derives each pair
secret from its random seed and the two IDs in node-key order. An edit
recomputes the matrix and rewraps all rows. Retained pairs keep their
secrets. Readmission changes the ID. A compromised admin backup plus
passphrase and recorded rosters can reconstruct historical pair secrets.
This trust consequence, the new admission exchange and synchronization
are outside the existing transport proof. Do not treat them as audited.

Signed address hints disclose local interface addresses to members.
The creator also signs additional non-private IPv4 addresses at creation.
Hints can go stale. Only fresh authenticated answers validate paths.
No default route or DNS changes occur in this mode.

## Optional internet discovery (experimental)

For cross-network discovery, opt in separately on each device before
starting the tunnel or issuing or accepting a ticket. This persists in
the private home. No path arguments are needed.

```sh
axis mesh --home ./alice internet on
axis mesh --home ./bob internet on
```

Use `internet off` on a stopped home to remove consent. Public test
services can see metadata and may be unavailable. Check their terms
before use. The test preset queries Cloudflare, Google, Xiaomi and
Bilibili STUN endpoints and tries both test.mosquitto.org and
broker.emqx.io for encrypted address exchange. Resolve at startup only.
A slow system resolver can delay startup. One common working broker
suffices. No broker is needed for reachable direct invitations.

Environment variables override the two lists independently even with
the preset off. An empty value disables that list. Use comma-separated
IPv4 addresses or DNS names with ports, up to four STUN observers and
two MQTT 3.1.1 brokers. For example, with placeholder addresses,

```sh
export AXIS_INVITE_STUN=192.0.2.1:3478,198.51.100.1:3478
export AXIS_HINT_MQTT=203.0.113.1:1883
```

- The invitation socket sends STUN Binding requests. A usable observation
  adds an IPv4 UDP endpoint to an AXI8 ticket, preserving LAN, IPv6 and
  optional helper hints. AXI8 requires an updated recipient. When observed IPs differ and exactly one tuple
  preserves the bound port, try that tuple. Other disagreements and
  silence leave AXI6/7 intact. A single response is only a hint.
  An inviter refreshes its binding every 15 seconds. An existing ticket
  cannot reflect subsequent mapping changes. Reissue it after roaming.
- Both ends try the same local discovery port. A busy recipient can
  fall back to an ephemeral port. The recipient can publish its observed
  IPv4 endpoint and fixed-port global IPv6 hint encrypted under a key
  derived from the one-time ticket. The inviter checks the ticket expiry
  and sends overlapping probes. Give the ticket enough lifetime for
  clock skew and delivery. Only the ordinary authenticated invitation
  can enroll a device. The five-second race may miss a slow broker.
- For managed networks with both lists available,
  startup and roster changes open an exchange using the pair probe
  secret. A 30-second ceiling leaves one 15-second lease for slow
  adapter startup and one for exchange. After a validated hint the
  remaining lifetime drops to at most two notice intervals (4 seconds). Each end observes its actual transport socket separately.
  Each publication carries the sender's random 16-byte challenge in
  the salt and echoes the peer challenge inside the encrypted payload.
  Accept a hint only after seeing the local challenge echoed. This
  exchange uses a local deadline and tolerates skewed clocks. Only
  verified path responses establish reachability. Each member tries its two
  neighbors in signed order and, on even rings, the opposite member.
  Skip duplicates and already verified IPv4 peers. This covers all
  pairs through four members. Larger groups still need reachable edges
  or volunteers. A lone restart may miss the other end’s exchange window.

With both families available, UDP admission gives IPv4 the first
350 ms probe interval. Managed paths prefer verified IPv4 and keep
IPv6 available for fallback. To isolate IPv4 in a fresh two-device
test, set `AXIS_MESH_IPV4_ONLY=1` on both clients for create, invite,
accept and connect. It suppresses global IPv6 hints and direct managed
IPv6 sockets. It does not change OS networking. Use a fresh network
without helpers or relays and verify both direct path logs and traffic.

MQTT uses a clean session, no retention and QoS 0. AXIS encrypts and
authenticates the address payload with a fresh salt and directional key.
The broker connection itself has no TLS. Observers and brokers see source
addresses, timing and traffic volume. A broker sees an opaque topic that
can link reconnects of the same pair. It can log, drop or replay messages.
No public service receives a ticket, roster, pair key or tunnel payload.
This extension is outside the transport proof. Do not assume that a
public broker enforces deletion or provides availability.

## Volunteer and owner consent

An existing reachable member can run `connect --share-invites`. This also
opts into member relay. Ordinary `--share-relay` keeps its tunnel-only
listener. Wait for the volunteer notice in the connected inviter's home
(`invite-helper`) before issuing an assisted invitation. Both endpoints
still use the ordinary invite and accept commands. Direct tickets without observed endpoints keep
the AXI6 encoding. Assisted AXI7 tickets require updated clients.

An invitation volunteer accepts registrations on its tunnel address.
The inviter signs a fresh challenge, the volunteer ID, expiry and a
ticket-derived routing key. The volunteer listens on its selected outer
addresses at HUB_PORT + 1 during an active registration. It checks a
fresh proof under the routing key and forwards a single fixed-length
encrypted application and response over the original tunnel connection.
It cannot issue a roster. It can observe timing, IPs and transfer size,
delay or drop delivery. Only one pending registration is supported.
Registration loss requires issuing another invitation after checking
the roster. The helper must remain reachable during admission. A
reachable TCP helper alone does not guarantee a working UDP data path.

Optional local files belong in the private device home, with owner-only
permissions. A ticket or signed roster cannot install these files.

- `allow-mapping` contains the authorized IPv4 gateway and a positive
  lease duration in seconds, separated by whitespace. The first lease
  waits for an authenticated UDP observation from a volunteer. This
  permits actual temporary gateway changes. Omit it to prohibit them.
- `allow-turn` contains the owner-operated TURN server IPv4 address,
  port, username and password separated by whitespace. Only allocations
  on that address are accepted in automatic mode. The credential must
  be provisioned locally on both clients. No public service is built in.

## Coverage

The [historical checklist](../AUDIT.md#implementation-checklist) has 35
runtime entries. Four milestones track previous acceptance. Four
allocation experiments stay in the lab. Four defensive reviews remain
reviews. The following rows describe triggers and limitations, not
independent field certifications.

| Entry | Automatic behavior and limits |
| --- | --- |
| A1 Public IPv4 | Signed hints enter authenticated UDP checks. |
| A2 IPv6 | Global IPv6 backs up IPv4 and stays under active verification. |
| A3 LAN | On-link signed IPv4 hints work without internet access. Explicit LAN beacon mode remains separate. |
| A4 Multiple uplinks | Rotate through the creator's additional IPv4 hints after misses. Live enumeration on every member remains open. |
| B1 UPnP IGD | Authorized automatic gateway fallback after PCP and NAT-PMP. |
| B2 NAT-PMP | Tried when PCP fails. |
| B3 PCP | First authorized lease provider. |
| B4 Lease lifetime | Renew at half the shorter granted or requested lifetime. Release on clean shutdown. |
| B5 Mapping failure | Failed paths request refresh. A previously selected gateway protocol can remain pinned. |
| B6 Nested verification | Compare gateway and witness addresses. Still require an authenticated peer response. |
| C1 STUN | Optional external observers use the relevant bound socket. Member observations require a verified path and a pair tag. |
| C2 Multiple observers | At most four current IPv4 tuples. Distinct network ownership cannot be assumed. |
| C3 Mapping behavior | Compare observations when address or port varies independently. Otherwise report unknown. |
| C4 Filtering | A volunteer checks another source port. Independent second-IP testing still needs an explicit listener. |
| C5 Hairpin | Detect a verified shared external address. No standalone classification without an external observation. |
| C6 Carrier NAT | Report suspected upstream translation on a gateway mismatch. No inference of carrier identity. |
| C7 UDP directions | Return a fresh challenge through authenticated control before publishing the observed endpoint. |
| C8 Idle lifetime | Probe a disposable socket at the existing idle intervals and adapt the upstream cadence. |
| D1 UDP punching | A volunteer or optional encrypted channel can exchange observed tuples. Both peers send checks from their data sockets. |
| D2 TCP simultaneous open | Encrypted offers use the volunteer's observed outer IPv4 address. Port rewriting can defeat this path. |
| D3 ICE | Host checks require eligible signed IPv4 hints and a control path. No arbitrary remote subnet. |
| D4 Peer reflexive | A tagged request can trigger a new source challenge. No traffic migration on receipt alone. |
| D5 Family racing | Dial both eligible families. A stalled transfer after initial contact can still delay fallback. |
| G1 Keepalive | Continue authenticated checks on active paths. With a live member relay, retire redundant TCP candidates and expire silent ones after two notice intervals. |
| G2 Roaming | Challenge a new source after the old proof expires. |
| G3 Migration | Keep the inner session while changing verified paths. |
| G4 Re-punching | Retry stale candidates and refresh observations. |
| G5 Network change | Recheck available hints. Full mobile handoff needs field validation. |
| G6 Multipath | Race eligible candidates with a single active direct path. |
| G7 Quality | Existing RTT, loss and switching thresholds select the direct family. |
| G8 Direct recovery | Prefer verified direct delivery after relay use. |
| H1 TURN | Local owner credentials plus an existing signaling path are required. |
| H2 Member relay | Discover an opted-in reachable peer through authenticated notices. No multi-relay convergence guarantee. |
| H3 Reverse connection | Registration travels outward from the inviter. Admission returns on the same stream. |
| H4 Temporary relay | Close the invitation bridge after delivery or expiry. Release TURN allocations on direct recovery. |

See [isolated tests](../lab/README.md). If two new devices have no usable
incoming address, no prior contact and no reachable consenting member,
a one-way invitation provides no return channel. Report that case as a
failed cold start, even if an assisted run succeeds.
