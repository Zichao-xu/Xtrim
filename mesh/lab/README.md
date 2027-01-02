# Native Linux checks

Run as root inside a disposable Linux VM or privileged container with TUN,
iproute2, ping, util-linux, nftables and Python 3.10+ for the test harness.
Extract the matching Mesh archive first. The engine is inside
the executable. Use a guest with no route from the test networks to
external hosts.

```sh
app="$PWD/xtrim/xtrim"
python3 native/interop.py "$app"
python3 lab/three.py "$app" --exit
```

`interop.py` needs no network privileges. It checks format 7 signing and
tampering, the removed entry points, signed exit and subnet roles, the exit
choice, local policy files and vault recovery.

The exit case makes A the gateway, with an outside host behind NAT and a LAN
host on its signed subnet. B reaches A only through a router and its default
route, chooses A as its exit and must keep its outer Mesh path on the uplink
once the exit's default routes capture A's outer address. C routes the subnet
without an exit and cannot reach the outside host. C then joins that LAN,
keeps an unplugged port with its address, and meets a foreign route in the
subnet's place, all without a restart. Withdrawing the roles
blocks outside traffic and unroutes the subnet while members stay reachable.
A build without the uplink binding loses its path to A. The test also
removes B's default route and replaces its uplink device, address and
gateway while the exit is active. Member, subnet and outside traffic must
recover in the same process with the same DNS configuration.
Set `LAB_EXIT_DNS_DELAY=35` to withhold the gateway's DNS replies beyond
the previous 30-second startup limit. The member must stay reachable
before the first DNS answer. Exit routes must appear only after it.

## Repeatable handoff check

Run `python3 -B mesh/lab/roam.py --compare-v66` from the repository
root for the seeded comparison with local history. An unrelated build
failure or an unexpected v66 pass fails the comparison. Omit the flag
in a checkout without history.

For actual private traffic, run each case in an empty Linux network and
mount namespace. Each command below creates its own test network.

```sh
lab() {
  sudo env XTRIM_FLOW_TEST="${XTRIM_FLOW_TEST:-}" unshare -m -n --propagation private sh -ec '
    mount -t tmpfs tmpfs /run
    mkdir /run/axis /run/netns
    ip link set lo up
    exec python3 -B "$@"
  ' lab "mesh/lab/$1.py" "$app" "${@:2}"
}
lab three --private-intro
lab discovery
lab private_fallback --stress 46
lab private_fallback --shuffle 46
lab private_fallback --tcp-roam
lab private_fallback --ice
lab private_fallback --ice-udp
lab private_mapping
lab private_mapping --no-stream
lab private_mapping --no-stream --via-member
lab private_mapping --rotate --no-stream
for mode in pmp upnp igd1 auto; do lab private_mapping "--$mode"; done
for legs in tt tu ut; do lab relay_legs --legs "$legs"; done
lab relay_legs --legs tt --via-member
lab relay_legs --two-relays
lab relay_legs --cold-tcp
lab relay_legs --cold-ice
lab relay_legs --warm-ice
lab relay_legs --gateway-down
lab private_v6
lab private_v6 --dual-delay
lab private_v6 --no-default
lab private_v6 --asymmetric
lab multi_uplink
for mode in exit exit-move exit-ice loss alias-loss rejoin lose-check slow small download three cold-aux sole-aux two-addresses; do
  lab multi_uplink "--$mode"
done
```

Use Bash and set `app` to an absolute binary path. The introduction case
blocks LAN broadcast and external services, changes both addresses, then
removes the helper and checks the original client during a link outage.
It exercises the interactive terminal through a pseudo-terminal with
the isolated member home mounted privately. The discovery cases
`silent-b` and `silent-c` drop one side's STUN requests. Both require
the peer hint to be verified before the observer times out. The
`late-service` case makes one side supply the only address after two
lost queries. Set `XTRIM_PREVIOUS` to a compatible previous binary to
test the receiving side with an older client.
The fallback case starts over TCP with UDP blocked. ICE uses the signed
private path for the initial exchange, then loses both fixed ports.
The dual-link case captures both directions at a private switch and
requires an independent answer on the second path before the cut.
TCP echo gaps include test pacing. Ping losses, on-wire bytes and
changes to the physical default are separate measurements. These
checks do not measure power or exercise a phone radio.

The cold-start cases require a source-specific route without a default,
including recovery after a silent outage. The two-address case routes each
uplink to a different signed address. For IPv6, the two private ULA
uplinks first carry the entire connection with outer IPv4 blocked.
The dual-delay case keeps IPv4 and IPv6 working together, delaying
one and then the other without dropping packets. Verify that application
data moves and the slower path continues to receive checks.
The no-default variant has only specific IPv6 routes at enrollment.
The asymmetric case delivers packets for a signed ULA via a different
interface and allows replies only from that signed address. The alias
loss test adds a second IPv4 address to the first NIC and requires the
duplicate records to use the other NIC after a missed check.

`--no-stream` blocks both inner TCP logins at a consenting volunteer.
It checks the rejected connections, the independently witnessed lease,
the actual mapped path and traffic after the volunteer stops. The
other cold-start modes allow the volunteer to establish the original
pair, then isolate it. Use `lab relay_legs --cold-turn /absolute/path/to/xt46-turn`
for the same test with an independent private TURN server. None of
these cases assumes an unpaired device can obtain credentials from MQTT.
The warm ICE test holds both logins and fixed-port UDP open until the
clients prove a high-port path. Remove both the volunteer and fixed UDP
and require fresh data on the same four application sockets.
Run `lab relay_legs --warm-turn /absolute/path/to/xt46-turn` to keep
private TCP and both logins live during allocation. Only TURN can
carry the same four flows after the cut. Both allocations must be
released when direct UDP returns.

`discovery` runs each channel alone, then without each channel. Its two
negative controls require working underlying IP routes and no discovery.
The routed case keeps the same admissions on two private subnets and
disables broadcasts, public services and TCP. `--tcp-roam` keeps external
UDP blocked from the start, moves both endpoints, changes the signed
roster and returns both endpoints to the original addresses at once.
`--shuffle` records the seed, actual addresses and fresh echo times for
two shuffled rounds. The uninterrupted endpoints are checked in both
directions. `--two-relays` forces separate initial logins and removes
the first shared volunteer while the same four application flows run.

For private TURN, build the test server from the already pinned sources
using the command in `mesh/lab/turn.c`. Run
`lab private_fallback --turn /absolute/path/to/xt46-turn`. Verify that
both allocations disappear on the server after direct UDP resumes.
Gateway cases run PCP, NAT-PMP, UPnP IGD 2 and IGD 1 on an isolated
router. The automatic case offers only IGD 2. It checks that the client
falls back after both UDP services fail. Each case checks live traffic,
withdrawal of the volunteer, a subsequent renewal, then removal of
the mapping and forwarding rules when the client exits.
The rotation case stops answering PCP on renewal. After the original
lease expires, NAT-PMP assigns a different port. An independent packet
must be dropped on the retired port. Verify the same TCP and UDP sockets
carry traffic through the new mapping in a fresh connection tracking zone.
The gateway-down case keeps the member relay and direct recovery usable
with no route to an authorized mapping gateway.
For the mobile transport, set `XTRIM_FLOW_TEST` to an absolute Linux
packet-flow test executable matching the guest. Run
`lab private_fallback --mobile-tcp "$XTRIM_FLOW_TEST"` for an initial
mobile connection with all outer UDP blocked. The provider must make
the outgoing TCP connection, switch to UDP and dial TCP again while
the four application sockets stay live. The lab checks the direction
of the connection, filters reverse dials and samples the endpoint's
listening sockets. Also run `lab multi_uplink --single`
and `lab multi_uplink --mobile`. The latter runs the common C transport at
both ends, with numbered 160-byte datagrams every 20 ms in each direction.
Each `handoff` row covers one switch from the first route edit through
the settling interval. It includes the gap across the switch boundary,
directional loss and duplicate bytes observed at the switch. Energy
stays null because this guest cannot measure a phone radio.
The download case uses one TCP connection and compares all 16 MiB.
The three-link case verifies all routes before separately leaving
each one available. It checks the two closed routes independently.
Cross-path copy counters count only records observed on both paths at
the private switch, excluding copies lost before that point.

From the repository root, `sh mesh/tests/connect.sh --roam-only` runs two
copies of the real Connect scheduler with a simulated clock and wire.
One end changes address. Its peer's listed address was stale from the
start, and there is no discovery service. Test both an explicit change
event and recovery from ordinary path checks. The output separates
two-way path verification from application packet delivery. Set
`XTRIM_ROAM_SWEEP=1` to include 100 additional seeded outages per mode.
Additional cases deliver a single hint before or after both endpoints
move, drop the first probe, reuse a cached address in either roster
order, restart with conflicting hints and return to the initial network
immediately. The two-round-trip check applies to known addresses without
loss. Cold conflicts and loss must still recover in the observation window.
With local history, `--roam-v66` runs the same no-event cases on v66
and is expected to fail. Neither result measures phone call continuity.

The one-way loss cases exercise a live request, a burst and an idle control
without any interface event. `sh mesh/tests/connect.sh --roam-v67` is the
negative control for the missed request and lease-boundary cases.

### Application and path size regressions

Run each case as root in its own empty Linux mount and network namespaces.
Use an absolute executable path outside /run. The test creates private
links and temporary identities, with public discovery disabled.

```sh
for mode in mtu nested-mtu relay-mtu recovery passive; do
  sudo unshare -m -n --propagation private python3 -B mesh/lab/path_service.py "$PWD/build/xtrim" "--$mode"
done
```

The first two cases change the middle link while keeping the endpoints
at 1500, including a VXLAN with 50 bytes of extra overhead. The nested
case uses nftables to carry only VXLAN on the underlay. Test DF at the
actual tunnel MTU, then repeat with a legacy 1420-byte sender. Check the
warm-up separately from steady-state DF ping and UDP. A TCP connection
must echo 16 blocks of 64 KiB, verified byte for byte. Traffic counters
include both directions and protocol overhead on the test interface.
The relay case forces traffic through a consenting member using nftables.
It checks each direction and both directions on each leg, including
cold starts and full-sized records after restoration.

The last two cases drop all outgoing packets on the client for 18 seconds
without changing its address. The ordinary TCP and Mesh TCP connections
stay open. Report the kernel retransmission timer separately from the time
to the first verified echo. Only the active case adds fresh UDP and TCP.

## Managed invitation tests

Use the same disposable guest with no physical uplink in the test namespaces.

```sh
python3 lab/three.py "$app" --managed
python3 lab/three.py "$app" --managed-v6
python3 lab/three.py "$app" --managed-offline
python3 lab/three.py "$app" --private-routes
python3 lab/three.py "$app" --restart
python3 lab/wan.py "$app" --invite-nat
python3 lab/wan.py "$app" --invite-remap
python3 lab/wan.py "$app" --invite-private
python3 lab/wan.py "$app" --invite-hints
```

The restart case stops and starts each side of a pair within one 15-second lease.
Both must pair again within five seconds. It then replays recorded pair requests
from the peer's own endpoint for 40 seconds. Exchanges must stay within the
per-peer limit and live traffic must continue.

The hints case runs local STUN and MQTT fixtures without internet access.
It checks a wrong transaction, conflicting ports, a split exit with one
port-preserving mapping, one missing observer,
an unavailable first broker,
the STUN-only negative control and a corrupt encrypted hint before the
valid frame. Start the inviter tunnel 16 seconds after its peer to cross
the first lease boundary. Both filtering NATs must pass UDP admission and application
traffic. The test stops both fixtures before 100 TCP echoes.

The online three-member cases require nftables inside the isolated guest.
The first joining member must use UDP over IPv4 or IPv6 respectively.
The dual-stack case also keeps a live TCP flow across IPv4 loss, IPv6
fallback, IPv4 restoration, loss of IPv6 and return to IPv4. The test blocks its admission TCP and drops every 41st incoming UDP
admission datagram. The second joining member must fall back to TCP.
Counters must show real drops. Invalid tags, truncated packets and
packets with trailing data must receive no response. The cases also
check expiry, replay rejection, live updates, an existing TCP session across
direct loss, relay, recovery and creator shutdown, then management
recovery while connected, withdrawal and a fresh enrollment with the creator offline.

The private routes case uses two RFC 1918 /24 networks with no external
uplink or discovery service. It tests a fresh routed invitation, then a
new group on a gateway-free LAN with the inviter's tunnel already up.
The same TCP connection must echo data after a move to the other /24
and again after the return. Both directions must also pass ping.

The NAT and remap invitation cases begin with fresh homes on different private subnets.
Unsolicited incoming traffic is dropped. The initial unassisted invitation
must fail without membership. In a separate group, a reachable volunteer
creates the group, admits the first NATed member by invitation and offers
invitation forwarding. That member restores management from the locked
backup with its local roster. Only its invitation crosses to the second
NATed member. A corrupted bearer must leave the offer usable.
The helper is an existing member on the isolated transit network.
Neither NATed endpoint gets a path option or preloaded roster.

The NAT invitation case stops the volunteer after authenticated direct
checks. The remap case uses different UDP source mappings by destination
and fully random TCP source mappings. It requires member relay logs
on both ends and rejects a direct result. Both cases verify at least
100 matching 1024-byte application echoes on one TCP connection.

The private invitation case repeats remap with two private transit
links. The volunteer advertises its first address. The second member
reaches it over the other link, where the NAT drops replies sent
from any other address. The UDP return check and application stream
must both pass after a change on an unrelated interface.

## Managed WAN paths

Use a disposable Linux container. Use `AXIS_MESH_USER=configured`
for an explicit userspace run. The default follows the normal engine policy.
The namespaces have no physical uplink. As in the three-member checks, the
harness runs the Mesh commands behind `xtrim create`, `invite` and `join`
(`accept` then `connect`), without installing boot services.

```sh
python3 lab/wan.py "$app"
for mode in v6 dual routed tcp reflexive remap member reverse rekey rekey-nat diagnostics idle roam hairpin ice multi turn readdress introduce; do
    python3 lab/wan.py "$app" "--$mode" || exit 1
done
```

A reachable member invites the two endpoints. The default moves one TCP
echo stream from member relay to direct UDP, blocks and restores the direct
path, then stops and restarts the volunteer. The harness reads the live
handshake times for the two endpoints by their assigned addresses.
`--member` keeps a separate volunteer running after the creator stops.
`--reverse` checks outbound TCP **inside** the member tunnels. The outer
transport still needs UDP. In both `--reverse` and `--rekey` the gateways
allow only the tunnel socket to reach the volunteer's transport listener.

`--rekey-nat` allows extra UDP mappings. After relay setup it adds 60 ms
of delay from the volunteer so that path probes can cross in flight.
Both clients must observe the 15 s idle return and select a 7.5 s probe
interval. The volunteer continues to probe every 350 ms. Both rekey cases
require 185 s on the original TCP connection, no path loss at the volunteer,
one relay login per endpoint and newer handshakes at both endpoints.
See the [regression evidence](../AUDIT.md#format-7-lab).

`--introduce` uses two NATs, one ordinary mutual member and no public
discovery service or relay. It checks the same TCP stream after the mutual
member leaves, then restarts both ends and checks traffic in both directions.
`--readdress` keeps the same signed exit while the gateway changes its
public address. It checks the source seen by an isolated TCP service,
a fresh DNS transaction to the exit, and the resolver configuration
recorded by the test tools. No real internet traffic is needed.

- `LAB_READDRESS_MEMBER` selects a second binary for the device using the
  exit. The positional binary runs the gateway and any volunteer.
- `LAB_READDRESS_CONFLICT=both|gateway|member|none` controls which end
  receives conflicting port observations. The default is both.
- `LAB_READDRESS_MODE=restart` (default) restarts the nodes after enrollment.
  `live` changes both external addresses in place. `relay` adds a consenting
  member and blocks direct transit after the gateway moves. In all modes
  the external service must see the gateway's new address.
- `LAB_READDRESS_PHASE` is the delay in seconds before restarting the client
  or changing the active links. The default 31 seconds crosses the initial
  30-second address exchange window.

`--dual` tests family loss and recovery, and
`--diagnostics` checks return traffic and alternate source ports.

`--tcp` and `--rekey-nat` need tc netem. `--turn` needs coturn.
The lease cases below use miniupnpd with the nftables backend and conntrack for recovery. Set
`LAB_WAN_PREFIX` to the first three octets of a synthetic isolated /24
accepted by miniupnpd. It rejects private, documentation and benchmark
prefixes. The transit link exists only in the guest.

```sh
for mode in pcp pmp upnp igd1 auto nested recovery; do
    python3 lab/wan.py "$app" "--$mode" || exit 1
done
```

## Managed scale

```sh
AXIS_MESH_USER=configured python3 lab/three.py "$app" --scale
```

The isolated bridge uses permanent neighbors for its virtual Ethernet
interfaces so that the shared Linux ARP cache need not hold 10,100 dynamic
entries. Mesh receives only invitations. Timing starts before creation,
after namespace setup. Each new member immediately starts its own tunnel.
The timer stops when all 101 members have the same signed directory and
each engine reports 100 handshakes for the expected peers. The harness
then sends one source-bound ping per ordered pair with the existing
0.4 s reply window. It reports every miss and retries only unanswered
directions, up to three attempts as in the former scale lab. Any direction
still unanswered fails the run.

The harness also reads UDP `RcvbufErrors` in every fresh network namespace
before and after probing, including IPv6 where available. The first sample
covers setup, including sockets closed by roster changes. The difference
covers the sweep and its retries. Either phase fails on any receive buffer
overflow even when every direction eventually responds. Counts cover all
UDP traffic in the namespace. They cannot identify which packet was lost.

The final sample reads each Mesh process and its engine child from
`smaps_rollup`. Summed RSS includes shared pages in each process and excludes
kernel memory, including the UDP queues. See the [queue experiment](../AUDIT.md#format-7-lab).

## Field and allocation checks

From the repository root build with
`sh mesh/lab/build-field.sh aarch64-linux-musl port-trials`.
On a matching Linux host run
`python3 mesh/lab/compare.py mesh/native/build/pq/aarch64-linux-musl/port-trials`.
Use Python 3.10 or newer. The default fixture uses seed 42. For the larger
random run append `--random` to use seeds 0 through 9.
The lab links the native node checks directly. All sockets stay on loopback.

Omit `port-trials` to build `field-pair` for arm64 or x86_64 Linux.
Use two authorized endpoints in private temporary directories with the
same disposable 32-byte random file named `secret` (mode 0600).
Run `field-pair SIDE LOCAL_IP LOCAL_PORT PEER_IP PEER_PORT` concurrently
on sides 0 and 1 with reversed tuples. Check Binding responses and verified
payloads on both sides. Remove both directories after the run.
For allocation observations only, compile `observe-allocation.c` with
a native C compiler. Supply the approved observer IPv4, first of four
reserved high ports and a nonzero hex marker. Filter captures by that marker
and destination. Keep only complete ordered quartets and anonymize labels.

## Offline admission experiments

From the repository root on a native POSIX host with the Core toolchain,
run the following. Set PROVERIF to the local executable if needed.

```sh
make -C core -f ../mesh/lab/offline.mk offline peer-scale
make -C core -f ../mesh/lab/offline.mk offline-model PROVERIF=proverif
```

The first test uses generated fixture keys, synthetic availability and
time, and a temporary private directory. The administrator is erased
before either applicant is generated. Two processes race to commit one
serial. After they exit, both applications must be rejected on replay.
A partial commit fails closed and can strand the invitation. The parent
verifies the winner and rejects a substituted receipt. The added member
pairs sequentially with each existing member using in-memory transcripts.
Each pair passes through the E047 device state machine, encrypted
1024-byte payloads both ways and removal. No discovery or network I/O.
The invitation seed uses the pinned ML-DSA implementation's internal
seeded key generation shared with the native client.

The scale test builds the shared kernel source against the existing
single-threaded host adapter with 16, 17 and the default
100 remote slots. Each run performs 100,000 route lookups,
seals and receives with all slots occupied and one key per remote.
Reported memory includes the table and one worker's keys. It excludes
platform allocations. Timings are local CPU time, not tunnel throughput.

The model checks that an admission requires approval and redemption,
a serial cannot bind conflicting keys, and admission remains reachable.
The negative control permits repeat signing and must break uniqueness.

In the disposable Linux guest, run `python3 mesh/lab/three.py BINARY --managed-offline`
as root. This uses the production CLI and exercises wrong signing seeds,
redeemer restart, creator shutdown, traffic, certificate tampering, replay,
return of the creator, reconciliation and withdrawal.

For driver testing load the matching module in a disposable Linux guest.
To test raw slot boundaries,
run `bash /path/to/mesh/lab/kernel-slots.sh` in the built Linux kmod
directory. Unload the test module afterwards.
