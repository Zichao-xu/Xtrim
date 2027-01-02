# Managed Mesh preview

Format 7 is the only network format. AXIS E047 and its vectors are
unchanged. Use matching clients for all members. Rosters signed by builds
before the signed subnet field cannot be read; create those networks again.

## Member hostnames

Format 7 peers share the system hostname on existing authenticated
heartbeats inside the member tunnel. Both sides advertise support with
block index one on V, S and I notices before including a name. Older
peers receive header-only notices. No public lookup or DNS entry is used.

Xtrim displays the live name and falls back to the roster when none is
available. Hostnames are self-reported labels, never identities or exit
permissions. Only ASCII letters, digits, dots, underscores and hyphens
fit this display field, up to 63 bytes. Renames propagate automatically.
The core resets its in-memory labels on a roster change or tunnel restart.
Desktop apps prefer a local nickname, then the reported name. They remember
the last name during temporary loss of contact while the app is open, keyed
by network and member. A peer without a name is identified by its address.

## Exit and subnet authorization

Use matching builds on all nodes. On the administrator, grant an existing
member the exit role and a reachable fallback IPv4 endpoint.
Use the member address first. The second address is outside the tunnel.
This replaces the fallback. Turning the role off also clears the fallback.
Format 7 uses this address for authenticated path discovery only. A lost
path no longer sends payloads directly to the static engine port.
Finish outstanding delegated invitations first.

```sh
xtrim mesh --home ./alice set-exit 10.77.0.1 192.0.2.1
xtrim mesh --home ./alice set-exit 10.77.0.1 off
```

The existing signed roster distributes the change. Offline clients enforce
it after sync. Each user selects the exit explicitly: `xtrim exit MEMBER_IP`
on a desktop, the exit list in Xtrim on a phone. The gateway can inspect
forwarded traffic and DNS. A desktop keeps Mesh's outer sockets on its
uplink while an exit is chosen ([outer route protection](README.md#exits-and-gateway-subnets)).

A signed subnet (`xtrim mesh set-subnet MEMBER_IP 192.168.1.0/24`, or `off`)
lets every member reach a private network behind that member. Members route
it unless it overlaps one of their own attached networks.

On OpenWrt, `xtrim gateway on` applies the router's signed roles to its
firewall and the service re-applies them at every start: WAN UDP 42421,
forwarding to WAN with exit DNS for the exit role, and for a signed subnet
forwarding to LAN and the router's own address on it
([the gateway itself](README.md#exits-and-gateway-subnets)). Other gateways configure
forwarding, return routing or NAT, and TCP/UDP DNS on the member address at
port 53 themselves. Restrict forwarding and DNS to trusted clients.

## Run

`xtrim create`, `xtrim invite` and `xtrim join` run these steps with the default
home and install the background service ([client guide](../../cli/README.md#form-a-network)).
The commands below keep explicit homes for tests and several networks on one device.

Use a private state directory for each device. Run with tunnel privileges.
On Windows use an elevated terminal and the bundled client. On Unix use
the same owner for every command. Run these commands on the creating device.

```sh
xtrim mesh --home ./alice create
xtrim mesh --home ./alice connect
```

In a second terminal on that device, choose an invitation lifetime in
seconds. This example gives the recipient five minutes.

```sh
xtrim mesh --home ./alice invite 300
```

Send the single printed hex line privately. Keep the inviter online.
On the new device, paste the line at the prompt.

```sh
xtrim mesh --home ./bob accept
```

Acceptance generates a device identity, checks the administrator pin
and signed enrollment and saves the roster. Start the tunnel with
`xtrim mesh --home ./bob connect`. A joined device may still lack a
verified path. Check actual application traffic.
`peers` lists signed membership. Linux, macOS and Windows also show
live connection information when the service is running. `peers --brief`
keeps the connection next to each IP and omits the full identifier.
The shared mobile core reports activity and counts outgoing bytes for
the display only while a direct or relayed member path is confirmed.
If member notices stop, this display can pause even while data still
flows. It never gates forwarding or recovery. A missing sample cannot
establish that another member is offline. To withdraw a member use
`xtrim mesh --home ./alice revoke MEMBER_IP`. Offline members enforce the
withdrawal only after receiving a newer roster. A disconnected subgroup
can retain stale permissions.

For relay consent, a member can start its own connection with
`--share-relay`. Clients discover the offer over an existing authenticated
tunnel and use the existing member relay. When two devices choose different
volunteers, an introduction can name a volunteer currently reaching both.
That suggestion cannot displace an active relay flow or an explicit choice.
Internet discovery is on by default.
All members need direct or relayed reachability to exchange changes.
Use one administrator writer at a time. There is no distributed fork
resolution. `create OUTPUT` also exports the first roster; that copy does not track later revisions.

## Single invitation with the administrator offline

After initial setup, a trusted member can opt in on its own device with
`xtrim mesh --home ./bob connect --redeem`. This is independent of relay
consent. Keep that member running. While connected, the administrator
can then run `xtrim mesh --home ./alice invite-offline 300`. Wait for the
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
For scripts supply a newline-terminated secret on standard input.

On a member with an up-to-date roster, even while connected, run
`xtrim mesh --home ./bob recover /private/admin.vault`.
A separate, idle admin home also needs a current signed network directory
as the last argument. Recovery checks correspondence to the supplied
roster. It cannot establish global freshness. It never copies a member
identity. A separate administrator still needs to deliver signed updates
to a connected member.

A private invitation pins the admin fingerprint and carries a random
one-time secret and address hints. Direct admission opens UDP and TCP
on the discovery port and races eligible IPv4 and IPv6 addresses. A
private IPv4 address from the accepted invitation can be tried across
subnets if the OS selects a private uplink. Local addresses, local
network and broadcast addresses, and sources on host-only /32
interfaces are excluded. The gateway can still drop the request.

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
invitation. If delivery is unconfirmed, let the same device join again with
a new invitation. An identity that is already a member gets the current roster.
A delivery acknowledgement confirms receipt of the encrypted response.
The recipient still checks the administrator, signature and member key.

Each admission has a fresh random ID. In format 7 the administrator signs
a directory with up to 101 members. Members authenticate fresh ML-KEM
exchanges using their device signing keys and confirm both sides before
installing a pair key. Discovery hints alone cannot establish a pair.
See the [design and limits](../../docs/mesh-phase-two.md).

The admission exchange, pair exchange and synchronization are outside the
existing transport proof. Do not treat them as audited.

Signed address hints disclose local interface addresses to members.
The creator also signs additional non-private IPv4 addresses at creation.
Hints can go stale. Only fresh authenticated answers validate paths.
Default routes and DNS change only for a chosen exit.

The mobile packet adapter restricts IPv4 TCP and UDP traffic on ports
53 and 853 delivered to the VPN to the chosen resolver. The same port list
drives the Windows rules. On iOS the tunnel resolver matches all domains
and explicitly disables fallback where supported. On macOS the default
supplemental resolver and its match order prefer the selected exit.
Resolver preferences alone do not block application-specific DNS.
Traffic outside the VPN, including local IPv6 where enabled, and DNS
over HTTPS are outside the mobile packet check.

On Windows the client first resolves the configured discovery hosts.
After installing the signed member routes, a dynamic Windows Filtering
Platform session restricts outbound TCP and UDP ports 53 and 853 to the
selected IPv4 member on the tunnel interface. This also blocks parallel
queries to physical adapters and IPv6 DNS servers. DNS can be unavailable
while the exit is unreachable. The session ends with the tunnel process.
The client does not change physical adapter DNS settings. Browser-managed
DNS over HTTPS on port 443, ordinary IPv6 traffic and the exit's choice of
upstream DNS providers are outside this policy.

## Automatic paths

The Xtrim binary owns discovery and recovery. A controller can choose an
exit and display status, but recovery runs with no controller connected.
The selected member stays the same when the route to it changes.

Connect tries the last verified address and port alongside the signed
hints. Each candidate needs a fresh authenticated answer. A new source can
complete that check while the old path is still live. The private
`last-paths` file keeps one hint per family for each peer. A changed
admission or network invalidates the hint. Missing or unreadable hints do
not prevent startup.

Signed and previously verified private addresses use the same route
check as an invitation, including after an uplink change. On an exit
client the route lookup uses the protected outer interface. A route
only permits a probe. Overlapping LAN addresses do not identify a peer.
Unsolicited private suggestions remain limited to the local subnet.
With packet information enabled, both address families can return a
check on the local address and interface where it arrived.
The last verified local and remote addresses remain paired in memory
for a possible TCP return. Local interface details stay out of the disk cache.

When a direct path is missing, members try LAN broadcast alongside cached
addresses, paired-member queries and the encrypted address exchange.
An ordinary member can introduce two verified peers. It coalesces address
changes and announces at most one changed pair per notice, giving recent
requests priority. A helper's own private observations stay within one
verified LAN. Across routed private networks, previously paired peers
can also exchange their own addresses through a mutual member. The
request and response use a fresh challenge and the existing end-to-end
pair key. The helper checks the sender's reported address against its
live observation. Only the signed service port is probed.
No notice grants relay, subnet or exit permissions.
Older peers ignore these optional notices. If both ends move and neither
has a working hint, a mutual member or an external channel, discovery
has to wait until one of those becomes available.

When an interface stays up during packet loss, fresh application traffic
can interrupt an idle retry delay for a previously verified peer, including
one reached by private TCP. A request cannot renew a proof.
Mesh can hold one unsent, sealed application record for one check window
when neither a direct path nor a relay is usable. It discards the record
on a roster change, timeout or shutdown. The sender's TCP implementation
still controls retransmission of application data.

Standalone desktop clients race UDP with private TCP over signed or
previously proved RFC 1918 address pairs. Only exact local addresses
and the signed service port can listen. A busy port allows a reverse
dial. Initial pairing still uses the signed exchange. A new source on
the same LAN can return to an unchanged destination using the existing
pair key and a fresh three-step proof bound to both IPs. A half-complete
proof cannot replace a working stream. The device remembers the last
proved pair across roster edits for the same admission. Revocation
discards it. A volunteer may dial out but listens only on the tunnel.
Mobile providers can dial a private desktop listener, without opening
one on the phone. A controller-managed Mac session keeps its constraints.

With multiple uplinks, the same scheduler checks IPv4 and IPv6 sources
against signed and previously verified destinations at startup and on
interface changes. Policy routing can require an explicit source even
when the default route lookup fails. The signed roster can include a
unique-local IPv6 address when no global address was found. Never
publish that address through public discovery or an invitation hint.
Without a default IPv6 route, a single eligible local network can
supply this address. Routed replies retain their original local
destination even if the receiving interface does not own it.
The bounded candidate slots and periodic checks apply per address family.
Each path needs its own authenticated round trip. During an overdue
check, the client can send the same sealed records on a verified second
path, including at most one recent burst. AXIS discards repeats.
When a check is overdue, the copy prefers a different verified NIC
over another address on the same NIC. An explicit host ICE range
keeps paired checks available even when a member relay is online.
When direct UDP is unavailable, a paired TCP stream can also
negotiate a locally configured TURN path regardless of which member
relay is online. Direct UDP recovery releases the allocations.
Rebinding an exit socket invalidates proofs tied to the old ports.
An already bound auxiliary socket retains its port across a default change.
Managed Mac sessions keep the controller's interface restrictions.
The mobile C transport listens for system network changes and checks
interfaces on the existing notice timer as a fallback. It cannot force
the OS to bring up a cellular route. A dropped path check can trigger
copies even if payloads still arrive. Losing only application data while
all checks succeed need not trigger this mechanism.

### Constrained UDP paths

When traffic exceeds the 1232-byte handshake budget, Connect tests
the active UDP path and any verified alternative separately. A pair of authenticated checks tests
that budget and the largest record seen on that path. After two rounds
where only the smaller check succeeds, Connect can carry a large sealed
record in two individually authenticated outer datagrams. It only does
this with a peer that answered the size check. The receiver accepts
parts on a live path, retains at most one probe window of incomplete
records, and passes a complete record to the original AXIS receiver.
The inner packet, AXIS format and system MTU do not change.

The checks are directional, including on each UDP leg to a member relay.
Large transfers trigger periodic rechecks. A large reply restores
single-datagram transport. The observations follow the verified path.
Smaller writes alone do not start measurement. The first
oversized records may still be lost before the path adapts. Old peers
keep receiving ordinary records and cannot recover from this limit by
themselves. This mechanism does not cover paths that cannot carry the
handshake itself or separate ICE and TURN transports.

## On-demand exit checks

Only an explicitly selected exit is tested. Mobile watches requests to
external IPv4 addresses and DNS requests to the chosen member. A real TCP
or UDP response can confirm access before a check is needed. Desktop Mesh
sees sealed lengths. It discounts keepalives and recent local membership
notices by peer and length. A matching application packet may be discounted
once. The classification affects scheduling only.

When a check is due, the client reuses two distinct public IPv4 addresses
from configured STUN discovery. It sends standard Binding requests through
the tunnel, without a member identifier or the application's destination.
The observers see the exit's address and source port. No new provider,
background timer service or authorization is added. Without two usable
addresses the active check stays inconclusive. The existing discovery and
membership schedules are independent of dashboard use.

An authenticated member notice must arrive during two unanswered rounds
before the check can report failure. An idle phone does not start another
round. A matching reply restores the observation. On macOS, Windows and Linux,
the second round also tries TCP handshakes through the selected tunnel
to the existing public discovery brokers, without sending application
data. A completed handshake establishes reachability. When UDP is silent
and two independent TCP checks cannot be made, the result is unknown.
Proxy-generated discovery addresses are excluded. Filtering all checked
services can still hide a working connection.
This is advisory and never changes routing, DNS or exit ownership.

## Internet discovery

Cross-network discovery is on by default: `create`, `invite` and `join`
need no extra step. `xtrim mesh internet off` on a stopped home disables
the public presets; `internet on` restores the default. Public test services see addresses and timing, and
may be unavailable. The preset queries Cloudflare, Google, Xiaomi and
Bilibili STUN endpoints and tries both test.mosquitto.org and
broker.emqx.io for encrypted address exchange. Every exchange uses the
services known by then and looks up the missing ones again. After a network
change, or when they fall silent, it looks up all of them.
A slow system resolver can delay startup. One common working broker
suffices. No broker is needed for reachable direct invitations.

Environment variables replace the two lists independently. An empty
value disables that list. Use comma-separated
IPv4 addresses or DNS names with ports, up to four STUN observers and
two MQTT 3.1.1 brokers. For example, with placeholder addresses,

```sh
export AXIS_INVITE_STUN=192.0.2.1:3478,198.51.100.1:3478
export AXIS_HINT_MQTT=203.0.113.1:1883
```

- The invitation socket sends STUN Binding requests. A usable observation
  adds an IPv4 UDP endpoint to an AXI8 ticket, preserving LAN, IPv6 and
  optional helper hints. AXI8 requires an updated recipient. When observed IPs differ and exactly one tuple
  preserves the bound port, try that tuple. Otherwise try the tuple that a
  strict majority reports, since proxy rules can divert a single service.
  Other disagreements and silence leave AXI6/7 intact.
  A preset broker without a real DNS answer may use a proxy's synthetic
  address, STUN never does. A single response is only a hint.
  An inviter refreshes its binding every 15 seconds. An existing ticket
  cannot reflect subsequent mapping changes. Reissue it after roaming.
- Both ends try the same local discovery port. A busy recipient can
  fall back to an ephemeral port. The recipient can publish its observed
  IPv4 endpoint and fixed-port global IPv6 hint encrypted under a key
  derived from the one-time ticket. The inviter checks the ticket expiry
  and sends overlapping probes. Give the ticket enough lifetime for
  clock skew and delivery. Only the ordinary authenticated invitation
  can enroll a device. The five-second race may miss a slow broker.
- For managed networks with a broker available, startup, route and
  roster changes can open an exchange using the pair probe
  secret. A 30-second ceiling leaves one 15-second lease for slow
  adapter startup and one for exchange. After a validated hint the
  remaining lifetime drops to at most two notice intervals (4 seconds). Each end observes its actual transport socket separately.
  Each publication carries the sender's random 16-byte challenge in
  the salt and echoes the peer challenge inside the encrypted payload.
  When a peer supplies an address, echo its challenge even if the local
  STUN round is still running. If neither end supplied an address yet,
  wait for the local result before using the first reply accepted by older
  clients. An empty acknowledgement can precede a usable hint in the
  same exchange. With exclusively private brokers, a private observer
  can supply a matching local address and bound port for an on-link
  recheck. A public broker, mixed broker set or invitation cannot use
  this private observation. An older peer that stays silent under these conditions
  can still prevent the exchange.
  Accept a hint only after seeing the local challenge echoed. This
  exchange uses a local deadline and tolerates skewed clocks. Only
  verified path responses establish reachability. Each member offers this to every
  member it cannot reach and keeps listening to the others, which may lose
  their path and return at any moment. One connection
  per broker carries all of them. A provider can keep the port and still pick
  the public address by destination, so a member offers every address its
  observers saw with that port, and the other end tries each in turn.
  A cellular network often gives every destination another random port. Such a
  member offers its address alone and knocks from 256 ports, while the member
  that keeps its port tries random ones at that address, 200 a second for up to
  10 seconds ([port_match.h](../connect/port_match.h)). Two networks that both
  count ports up announce the next one to each other and open 256 sockets toward
  it. If either changes ports at random and the other changes them too, they stay
  out of reach, and the log says so. Unanswered offers slow down as the list
  grows, so a longer list does not load the broker more. Both ends need this
  version: up to v70 a member only met its neighbors in signed order.
  The log line of an unreachable member says how far the exchange came.

With both families available, UDP admission gives IPv4 the first
350 ms probe interval. Once enrolled, both verified families compete
on loss and latency. Small changes retain the working route. A stalled
or substantially slower route can yield to the other family while
both keep answering checks. To isolate IPv4 in a fresh two-device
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
  waits for an authenticated UDP observation from a volunteer. A paired
  volunteer can also return an observation over the existing member
  tunnel without a working relay stream. The same channel can carry
  the granted port back to that volunteer. It matches the external IP
  against a current UDP proof and shares private hints only on the same
  verified LAN. Each recipient must prove the path. A lease may supply a port for
  encrypted discovery only while its outside address still matches. This
  permits actual temporary gateway changes. Omit it to prohibit them.
- `allow-turn` contains the owner-operated TURN server IPv4 address,
  port, username and password separated by whitespace. Only allocations
  on that address are accepted in automatic mode. The credential must
  be provisioned locally on both clients. No public service is built in.

## Coverage

The [historical checklist](../AUDIT.md#implementation-checklist) has 35
runtime entries. Four milestones track previous acceptance. Four
allocation experiments stay in the lab, except the port search for a member whose port changes. Four defensive reviews remain
reviews. The following rows describe triggers and limitations, not
independent field certifications.

| Entry | Automatic behavior and limits |
| --- | --- |
| A1 Public IPv4 | Signed hints enter authenticated UDP checks. |
| A2 IPv6 | Probe eligible IPv6 addresses independently. Unique-local hints stay within signed membership. |
| A3 LAN | On-link signed IPv4 hints work without internet access. |
| A4 Multiple uplinks | Check eligible interface and endpoint pairs, subject to host permissions and the per-family slot budget. |
| B1 UPnP IGD | Authorized automatic gateway fallback after PCP and NAT-PMP. |
| B2 NAT-PMP | Tried when PCP fails. |
| B3 PCP | First authorized lease provider. |
| B4 Lease lifetime | Renew at half the shorter granted or requested lifetime. Release on clean shutdown. |
| B5 Mapping failure | A missing gateway leaves other paths usable. Automatic mode tries the next approved protocol after a failed renewal and lease expiry. An explicit protocol stays fixed. |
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
| D2 TCP simultaneous open | Encrypted offers use the volunteer's observed IPv4 address. Port rewriting can defeat this path. A proved stream outlives its introduction channel. |
| D3 ICE | Host checks require eligible signed IPv4 hints and a control path. No arbitrary remote subnet. |
| D4 Peer reflexive | A tagged request can trigger a new source challenge. No traffic migration on receipt alone. |
| D5 Family racing | Dial both eligible families. A stalled transfer after initial contact can still delay fallback. |
| G1 Keepalive | Continue authenticated checks on active paths. Retire redundant TCP candidates and expire silent ones after two notice intervals. |
| G2 Roaming | Challenge an authenticated new source immediately. Keep the previous path until fresh proof or expiry. |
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
