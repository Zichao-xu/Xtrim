# AXIS Mesh native client

See [managed Mesh](MANAGED.md) for one-use admission, automatic paths
and signed roster updates. Signing reads the administrator passphrase
from the terminal or standard input.

Use matching AXIS builds on every member and driver. For multi-exit groups
see [direct groups](#direct-groups-and-exit-selection).

Mesh prefers the matching AXIS kernel driver for tunnel traffic. Discovery,
handshakes and the relay stay in userspace. Without a compatible driver
Mesh uses the userspace engine. If the driver fails during a session, Mesh
reconnects once in userspace and rebuilds routes from the signed network.
Traffic can pause during reconnection. Restart Mesh to retry the driver.

Matching drivers support 100 remote peers and default exits in groups of any
size: the driver checks each packet's source against the longest matching
route across all members. Update the service and driver together.

## Connect members

Use `axis connect` on Linux, macOS or Windows, or `./axis-mesh connect` in the
standalone Linux package. The signed membership controls admission and
addresses. The administrator can stay offline after enrollment. Discovery
cannot add members, grant exit rights or replace the pinned administrator.

A reachable member can volunteer to introduce other members and relay
ciphertext. Use the same signed network on all three devices. No hub
card is needed. For example, A has tunnel address 10.77.0.1 and a
reachable network address assigned to its interface. Replace the example
addresses with your own. Allow TCP and UDP 42421 on A.

```sh
# A
sudo axis connect network --assist 192.0.2.1
# B and C
sudo axis connect network --seed 10.77.0.1@192.0.2.1
```

The seed address is a hint. The remote must prove the named member
identity. Repeat `--seed` for backup addresses. The client tries one
at a time and retries on failure. A relay sees endpoints and timing.
Only the destination member can open the inner tunnel traffic. Use
trusted volunteers. A volunteer can withhold introductions or drop
traffic. Members connected to unrelated seeds do not automatically
find each other across those seeds.

Add `--lan eth0` on a trusted adapter for simultaneous LAN discovery.
Broadcasts reveal the network digest and member ID on that link.
Without this flag there is no broadcast. Direct paths can outlive
the seed. A cold start still needs a reachable contact, a direct
endpoint or LAN discovery. Omit the network directory after enrollment.
Repeat the connection options on restart. Listening and broadcasting
permissions are scoped to the running command.

The existing signed formats remain valid. Format 4 supports 2–17 members
and an optional dedicated hub. Format 5 supports 2–100 members with a map.
LAN beacons retain the 17-member limit. A volunteer uses the existing
bounded relay pool (34 incoming streams including pending logins).
Exit and subnet routes require static endpoints. The old
`up DEVICE [NETWORK]` and `join [NETWORK]` commands use the same connection
loop. Use `connect` for new deployments.

Extract the archive for your architecture to a protected directory.
Keep the two symlinks. The single static executable runs Mesh by default
and the AXIS tunnel engine when invoked as axis-tun.
Linux needs root for startup, TUN, procfs and a shell; interfaces and routes
use netlink, so no iproute2 or ip-full is needed.
No Python, pip, OpenSSH, external crypto library or database is required.

On Windows run the extracted `axis.exe` as administrator to connect.
Keep `axis-mesh.exe` and `wintun.dll` beside it. The default private home is
`%ProgramData%\AXIS-Mesh`, open to Administrators and SYSTEM so the `axis`
service can use it. Let the client create it. A home made earlier in
`%LOCALAPPDATA%\AXIS-Mesh` keeps working for its user until moved. On Linux the default is `/var/lib/axis-mesh-pq`
or `/etc/axis-mesh-pq` with the OpenWrt gateway package.

## Link a client to OpenWrt

Install the matching client ZIP and OpenWrt `axis` package. Keep the entire
ZIP together. Use a trusted router with a verified SSH host key, root SSH
access, fw4, standard lan/wan zones, WAN masquerading and an unused axis0.
Link reserves 10.203.77.1 and 10.203.77.2. Check that
they are free. Use a fresh default Mesh home on each device.

On the client, replace ROUTER with the SSH destination you already trust.

```sh
axis link ROUTER
axis peers
axis connect
```

Link runs once. It creates keys locally on each device, signs a two-member
network on the client, and sends the signed membership over SSH. It enables
the router service at boot and opens IPv4 UDP 42100. A new firewall zone
permits ping and forwarding from the signed client to LAN and WAN.
An existing firewall.axis zone covering axis0 retains its policies, which
may grant broader access. Only link devices you trust with that access.
On the router, `axis gateway off` stops the service and removes managed
firewall settings. It retains the enrollment for reuse.

Connect runs in the foreground. On the home subnet it uses the local router
address. Elsewhere it uses the WAN IPv4 recorded at link time and routes
the home subnet after a successful ping. Stop with Ctrl-C. Reconnect
after moving networks. Run link again to refresh a changed WAN address.
Overlapping home and remote networks, upstream NAT without a port forward,
and automatic relay fallback are outside link.

For an IPv4 exit, run `axis connect --exit-v4` instead. This trusts the peer
for all IPv4 source addresses and installs two /1 routes until disconnect.
Upgrade the gateway first. The client checks the signed peer's DNS
service through the tunnel before installing the default routes. If the
check fails, the connection exits. The system gets a temporary default
resolver for the duration of the exit session. Ordinary connections leave
DNS alone. IPv6 and more specific routes remain local. Scoped resolvers,
applications with private DNS and direct DNS traffic can bypass system
preferences. This mode does not guarantee leak prevention.

The managed OpenWrt service uses the existing dnsmasq executable as a
separate, uncached forwarder on axis0 (TCP and UDP 42153) to the router's
resolver at 127.0.0.1:53. Keep that resolver operational. Custom zones must
allow this port from trusted tunnel peers. Linux and Windows also need
port 53 on the signed exit address. The managed zone redirects only this
destination to the same listener. Linux clients need resolvectl or
openresolv for exit mode. Windows uses the tunnel adapter DNS settings. No WAN DNS listener is needed.
The upgrade hook refreshes running managed services. Stopped gateways
remain stopped. No device-name service is included.

Use `axis peers` for the signed roster and
`sudo axis show INTERFACE` for live handshake and byte counters on macOS.

## Direct groups and exit selection

Use a signed direct map for 2–100 devices, including any number of exit
candidates. A client uses at most one exit. Format 4 pairs, discovery and
hub networks remain compatible with their existing limits. Format 5
requires updated direct clients and a trusted administrator. Upgrade
gateways first. Keep the same administrator and increment the signed
version when migrating an existing pair.

Create each device's card locally. For example, on a Mac run
`sudo axis mesh init 10.77.0.3 > client.card`. On each OpenWrt gateway use
`axis gateway card 10.77.0.1 > first.card` with a unique private address.
Transfer public cards to the administrator over an authenticated channel.
Verify ownership before signing. Keep private homes on their own devices.

Create a UTF-8 text file named `direct.map`, one row per card. Columns
are tunnel IP, short name (one token, up to 63 bytes), reachable IPv4
endpoint or dash for passive, and role. Replace documentation addresses.
Endpoints must be distinct. Forward UDP 42100 to each listening device.

```text
10.77.0.1 east 192.0.2.1 exit
10.77.0.2 west 192.0.2.2 exit
10.77.0.3 laptop - peer
```

On the administrator:

```sh
sudo axis mesh sign network first.card second.card client.card --map direct.map --version 2
sudo axis mesh verify network
```

Transfer only the resulting network directory securely. Verify the
administrator fingerprint independently on every recipient before first
enrollment. All members are trusted for peer traffic and can use every
listed exit. An exit can observe and control forwarded traffic and DNS.

On each OpenWrt exit, stop any previous managed gateway with
`axis gateway off` before replacing membership. Run
`axis gateway group /path/to/network`. This enables boot and WAN forwarding
for the signed group. The managed group zone does not enable LAN forwarding.
Existing custom zones retain their own policies. Other Linux members can use
`sudo axis mesh connect /path/to/network` with a reachable endpoint or an
inbound connection from a peer. Generic Linux systems need their own
forwarding and DNS service to act as exits.

Stop the old connection before enrollment. Run the following as an administrator, omitting sudo on Windows.

```sh
sudo axis mesh enroll /path/to/network
axis peers
axis connect --exit-node 10.77.0.1
```

Stop with Ctrl-C and reconnect with a different signed ID or tunnel IP.
Run `axis connect` without an exit for member routes only. Use
`axis peers --json` for identities, names and authorization. The roster
does not imply reachability. Two passive devices cannot initiate to each
other. This direct mode does not provide automatic rendezvous, failover,
subnet advertisements, IPv6 egress or a kill switch. Reissue and distribute
a higher version to all members for changes. Do not reuse an old bundle.

## Create a group

Allow LAN UDP discovery on 42420 and the tunnel on 42100. Use one IPv4
address on the LAN adapter. Select unused private tunnel addresses.
On A and B respectively, create public cards.

```sh
sudo ./axis-mesh init 10.77.0.1 > a.json
sudo ./axis-mesh init 10.77.0.2 > b.json
```

Collect the public cards on a trusted administrator machine. Check
each card against its owner. Keep the administrator private key there.

```sh
sudo ./axis-mesh --home /var/lib/axis-mesh-pq-admin sign network a.json b.json
```

Copy only the signed network directory to each node over a trusted
channel. Verify admin.pub independently before first use. The verify
command checks consistency with that bundled key, not who supplied it.
Replace eth0 with the actual LAN adapter.

```sh
sudo ./axis-mesh verify network
sudo ./axis-mesh connect network --lan eth0
```

Ping the other tunnel address. Ctrl+C stops the tunnel. Resume with
`sudo ./axis-mesh connect --lan eth0`. Sign replacements into a new directory
with a higher `--version` and restart each member with the replacement
bundle. The first accepted group pins its administrator. Older and
conflicting versions are rejected. Removing a node requires distributing
the new policy to the remaining participants.

Native state lives in /var/lib/axis-mesh-pq. Keep this directory
private (0700). On first use compare the administrator fingerprint from
verify with the fingerprint from sign via an independent channel.
Every sign operation rotates all pair secrets. Distribute exactly the
same bundle to all members, including the hub. Increment the version
even when the addresses stay the same.

## Connect across networks

For a dedicated hub, use the same package on all hosts. Create the same public cards
as above. Choose a separate hub with a reachable address assigned to
its interface. Allow inbound TCP and UDP 42421. Replace the example
addresses below. Use one IP or a comma-separated pair, one per family.

```sh
sudo ./axis-mesh hub-init 192.0.2.1,2001:db8::1 > hub.card
```

Give the administrator only hub.card and check it independently.
Keep hub.pq private. On the administrator machine, sign a WAN group.

```sh
sudo ./axis-mesh --home /var/lib/axis-mesh-pq-admin sign wan a.json b.json --hub hub.card
```

Transfer the signed wan directory to the hub and each member. Verify
the administrator key independently and run `sudo ./axis-mesh verify wan`
on each host. Run `sudo ./axis-mesh hub wan` on the hub and
`sudo ./axis-mesh connect wan` on each node. Ping the other tunnel address.
Omit wan on restart. Use separate homes for unrelated groups.
The administrator signature pins the hub's public key and addresses.
Rotate with a new hub home and a higher signed version for every node.

Use `connect wan --relay-only` to disable direct UDP. Otherwise, optional
`--stun IPv4:PORT` flags query up to four trusted observers. This shares
your UDP address with them. Reports are diagnostic only. The hub sees
member addresses and traffic timing. AXIS encrypts tunnel traffic end
to end. The hub channel uses AXIS over TCP
with ephemeral ML-KEM-768 and a required pair secret. ML-DSA-44 signs the public cards, the
administrator policy and both login proofs bound to AXIS CONF.

## Optional IPv4 observations

Run `connect` with `--check-udp` on the member and enable the same flag on
its volunteer listener or dedicated hub. Both need the updated build.
The listener reports the preceding challenge over the encrypted stream.
An unseen outbound packet leaves return reachability unknown. An observed
packet with no confirmed reply does not identify where the reply was lost.
Silence from an older listener is not a filtering result.

For a controlled filtering test, give the listener a second local IPv4
address and add `--filter-ip SECOND_LOCAL_IPV4` on that listener only.
This applies to all connected IPv4 members. Use consenting test peers.
After a verified round trip the listener sends two 32-byte authenticated
datagrams per successful observation, changing just the port and just
the IP respectively. The client checks both source and token. No reply
is an observation, not a permanent NAT classification. Reports do not
change routing. Stop the diagnostic run to end the extra probes.

A verified direct endpoint matching the observed external IPv4 address
is reported as shared. Confirm hairpinning with gateway counters. The
shared address alone cannot distinguish NAT topologies.

## Additional paths

Use updated clients and a shared, updated seed for coordinated checks.
These options are opt-in. The tunnel still authenticates all data.

- On both endpoints, `--tcp` tries IPv4 simultaneous open using the
  source address observed by the seed. This works with compatible,
  port-preserving NATs. It opens no listening port.
- `--ice-net 10.8.0.0/16` selects local and remote IPv4 host candidates
  for ICE. Choose a narrow, trusted range. The seed passes encrypted
  offers. Each peer checks the selected tuple and a pair-key challenge.
- To use TURN, set `--ice-net` to the allowed relay range and add
  `--turn-file /absolute/path` on each endpoint. Use a private file
  owned by the running user (0600) containing one line of four fields
  `SERVER_IPV4 PORT USER PASSWORD`. Use a trusted UDP TURN server with
  long-term credentials. This option uses relay candidates in place of
  host candidates. A verified native direct path releases the allocation.
  An unacknowledged release may leave it alive until server expiry.
- A third member can use `--share-relay` to accept authenticated streams
  at its signed tunnel address. The other members add `--via-member MEMBER_IP`
  for backup after losing the original seed. They need working direct
  paths to the volunteer. A volunteer does not need a public listener.
- `--idle-test` uses a disposable UDP socket and a listener running
  `--check-udp`. The 5 s and 15 s samples bound observed return
  reachability. Live IPv4 checks use half a surviving interval. The
  hourly estimate covers transmitted path checks and replies only.
- `--mapping auto --gateway GATEWAY_IPV4 --lease SECONDS` explicitly
  requests an inbound UDP mapping on a trusted router. The seed must
  enable `--check-udp`. Auto tries PCP, NAT-PMP, then UPnP. Select
  `pcp`, `pmp` or `upnp` to use only one method. An external peer
  must authenticate the mapped path. A gateway address mismatch can
  indicate upstream NAT. It cannot identify the carrier. Normal shutdown
  requests removal. After a crash the gateway controls expiry.

## Live direct membership

Start `axis connect NETWORK --watch` with a signed format 5 direct map
and no exit or discovery options. Sign a higher version with the same
administrator. To change a host address, issue a fresh card with
`init` in the same member home and update the map. Distribute the new
bundle to each member, atomically replace the directory or its symlink
and send SIGHUP to each Mesh process (Ctrl+Break on Windows). The administrator can stay offline
between edits. Invalid signatures and stale versions are ignored.
Removal of the local identity stops its tunnel. Unchanged identities
keep established sessions and use new pair secrets for future handshakes.
Keep edits within the running engine's capacity. Restart when crossing
the driver's remote-peer capacity. Live updates carry host routes and
cannot swap two occupied addresses in a single update.

## Enrollment and trust

Start a new group with fresh homes on every host. Keep existing keys and
rollback records intact. Configurations from the retired Python, SSHSIG
and TLS implementations cannot join. Verify each public card with its owner before signing.
A signature on a card proves possession of the signing key only.

The trusted administrator generates a different 256-bit secret per pair.
Each recipient gets its own ML-KEM-768 encapsulation and an AES-256-GCM
encrypted row of secrets. The administrator signs the entire roster and
all encrypted rows. Provision offline on a trusted machine. A compromised
issuer can impersonate members. The hub receives only its own row.

Each node derives separate tunnel and probe keys from its pair secrets
and the signed policy digest. AXIS uses the tunnel key in its PSK slot.
Member control streams derive a separate key with the existing AXIS KDF
using the tunnel PSK and the label `AXIS member control` without a trailing
NUL. This separates the stream and tunnel handshake contexts for the same
two identities. Dedicated hub credentials retain their original derivation.
UDP discovery and path checks use HMAC-SHA3-256. These keys rotate on a
new policy. They are separate from the session traffic keys. No large
signature travels in a UDP probe.

## Build

Run `make mesh` for Linux at the AXIS repository root with Zig 0.15.2,
shasum and tar. Use `sh mesh/native/darwin.sh` on macOS. For Windows use
`sh mesh/native/windows.sh amd64` or `sh mesh/native/windows.sh arm64`.
The x64 build needs NASM. The Windows build fetches the verified Wintun SDK.
The first build also needs curl to fetch pinned C sources for libjuice, miniupnpc
and Argon2. The build verifies their SHA-256 digests before extraction.
Both archives and SHA256SUMS are in mesh/native/build/pq/packages.
The build uses the core from the same checkout. See source/NOTICE for licenses.
