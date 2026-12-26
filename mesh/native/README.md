# Xtrim native client

Mesh has one network format, managed format 7 ([D017](https://github.com/Zichao-xu/AXIS/blob/main/docs/kb/decisions/D017-one-way-to-form-a-network.md)).
`xtrim create`, `xtrim invite` and `xtrim join` form a network and install the
background service ([client guide](../../cli/README.md#form-a-network)). See
[managed Mesh](MANAGED.md) for admission, automatic paths and signed roster
updates. Signing reads the administrator passphrase from the terminal or
standard input. Standalone core profiles (`xtrim up -f`, `init`, `pair`,
`peer add`) are the core's host interface, not a way to form a Mesh network.

Use matching AXIS builds on every member and driver. Mesh prefers the
matching kernel driver for tunnel traffic. Discovery, handshakes and relays
stay in userspace. Without a compatible driver Mesh uses the userspace engine
and says why ([D016](https://github.com/Zichao-xu/AXIS/blob/main/docs/kb/decisions/D016-no-silent-userspace.md)).
If the driver fails during a session, Mesh reconnects once in userspace and
rebuilds routes from the signed network. Traffic can pause during
reconnection. Restart Mesh to retry the driver.

Matching drivers support 100 remote peers and default exits in networks of
any size: the driver checks each packet's source against the longest matching
route across all members. Update the service and driver together.

## Exits and gateway subnets

The administrator grants roles in the signed roster. Every member receives
the change with the next roster update. A role alone routes nothing.

**Addresses.** Every member has its signed IPv4 address and an IPv6 address
that every device computes from the signed roster (`member_ip6`): `fd`, 40
bits of the network's identity, a zero subnet, then the first 64 bits of the
node ID. It stays the same for as long as the member keeps its identity, and
`xtrim mesh peers` shows it. Programs before 64 drop IPv6 from newer members.
A system without IPv6 keeps the network and says so once in its log.

```sh
xtrim mesh set-exit MEMBER_IP ENDPOINT_IPV4    # or off
xtrim mesh set-subnet MEMBER_IP 192.168.1.0/24 # or off
```

- **Exit.** A device opts in with `xtrim exit MEMBER_IP` (or `off`); the
  service restarts and applies it. The choice stays in the device's private
  home; a roster cannot set it. Only a signed exit can be chosen, never the
  device itself. IPv4 beyond the members and system DNS then go through the
  exit. The default routes appear after the exit's authenticated pair answers
  a DNS query through the tunnel. IPv6 beyond the members follows once the
  exit says that it forwards it, and stays local until then (blocked on
  phones in a protected session). An exit says so while the file `exit6` is
  in its home; `xtrim gateway` on OpenWrt keeps that file and translates the
  members' addresses. If the administrator withdraws the role, or the exit
  loses IPv6, that traffic stays blocked until the device clears or changes
  its exit.
- **Subnet.** A signed subnet is a private IPv4 network behind one member,
  inside one RFC 1918 block, written as its base address, overlapping no
  member and no other signed subnet. Every member accepts that member as the
  source of the subnet and routes it through the tunnel, unless the subnet
  overlaps a network the device is attached to (for example, at home on the
  same LAN). Every platform, phones included, checks this again every two
  seconds, so the route follows a device that leaves or comes home without
  reconnecting. Away from home on a network with the same range, the local
  network wins; `subnetLocal` in `xtrim mesh peers --json` and the apps say
  so. The route is installed as two halves, which leaves the LAN's own route
  in place. If another program owns such a route, the subnet stays unrouted
  and Mesh tries again. No device opt-in is needed.

The gateway forwards only after its owner enables it. On OpenWrt run
`xtrim gateway on` once after `xtrim join`: it opens UDP 42421 on WAN and, for
this router's signed roles, forwarding to WAN with exit DNS (the exit role)
and access to LAN and the router's address on it (a signed subnet). The service re-applies the roles at
every start; `xtrim gateway off` removes the rules. LAN hosts need no route:
the router owns the member addresses. Other systems configure forwarding,
NAT and TCP/UDP DNS on the member address at port 53 themselves.

**The gateway itself.** Its address on a signed subnet belongs to that
subnet, so members also reach the router's own services there: dashboard,
SSH and any other port, as a device on the LAN does. The rule names the
signed subnet only. It follows roster changes at the next service start and
goes away with the subnet or `xtrim gateway off`. The router's member
address, its addresses on other networks and WAN stay rejected. Sign a
subnet only where every member may use that LAN, and keep passwords on the
router's services. `packages/scripts/gateway-input-lab.sh` checks this with
the real fw4 in a disposable Linux guest.

**Outer route protection.** While an exit is chosen, Mesh keeps its own outer
IPv4 sockets on the uplink found before the default routes appear: path
probes, member relay streams, TCP candidates and MQTT address exchange never
enter the tunnel, wherever paths move later. This is one rule for every
platform, applied where Mesh opens a socket (`SO_BINDTODEVICE` on Linux,
`IP_BOUND_IF` on macOS, `IP_UNICAST_IF` on Windows). ICE is off while an
exit is chosen, since libjuice owns its sockets. A later change of uplink
needs a restart.

## Additional paths

These options are opt-in. The tunnel still authenticates all data.

- `--ice-net 10.8.0.0/16` selects local and remote IPv4 host candidates
  for ICE. Choose a narrow, trusted range. Each peer checks the selected
  tuple and a pair-key challenge.
- To use TURN, set `--ice-net` to the allowed relay range and add
  `--turn-file /absolute/path` on each endpoint. Use a private file
  owned by the running user (0600) containing one line of four fields
  `SERVER_IPV4 PORT USER PASSWORD`. Use a trusted UDP TURN server with
  long-term credentials. A verified direct path releases the allocation.
- A member can use `--share-relay` to accept authenticated streams at its
  signed tunnel address. Others add `--via-member MEMBER_IP` as a backup.
  They need working direct paths to the volunteer.
- `--mapping auto --gateway GATEWAY_IPV4 --lease SECONDS` requests an
  inbound UDP mapping on a trusted router. Auto tries PCP, NAT-PMP, then
  UPnP; `pcp`, `pmp` or `upnp` selects one. An external peer must
  authenticate the mapped path. Normal shutdown requests removal.
- `--stun IPv4:PORT` adds a trusted observer. It sees your UDP address.

## Trust

Each admission is signed by the administrator. Members authenticate fresh
ML-KEM-768 exchanges with their device signing keys and confirm both sides
before installing a pair key; discovery hints alone cannot establish a pair.
Member control streams derive a separate key with the existing AXIS KDF
from the pair key and the label `AXIS member control` without a trailing
NUL. UDP discovery and path checks use HMAC-SHA3-256 under keys derived from
the two admission IDs. No large signature travels in a UDP probe.

## Build

Run `make mesh` for Linux at the AXIS repository root with Zig 0.15.2,
shasum and tar. Use `sh mesh/native/darwin.sh` on macOS. For Windows use
`sh mesh/native/windows.sh amd64` or `sh mesh/native/windows.sh arm64`.
The x64 build needs NASM. The Windows build fetches the verified Wintun SDK.
The first build also needs curl to fetch pinned C sources for libjuice, miniupnpc
and Argon2. The build verifies their SHA-256 digests before extraction.
Both archives and SHA256SUMS are in mesh/native/build/pq/packages.
The build uses the core from the same checkout. See source/NOTICE for licenses.
