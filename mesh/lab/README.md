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
A build without the uplink binding fails this case: B loses its path to A.

## Managed invitation tests

Use the same disposable guest with no physical uplink in the test namespaces.

```sh
python3 lab/three.py "$app" --managed
python3 lab/three.py "$app" --managed-v6
python3 lab/three.py "$app" --managed-offline
python3 lab/three.py "$app" --restart
python3 lab/wan.py "$app" --invite-nat
python3 lab/wan.py "$app" --invite-remap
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
fallback and return to IPv4. The test blocks its admission TCP and drops every 41st incoming UDP
admission datagram. The second joining member must fall back to TCP.
Counters must show real drops. Invalid tags, truncated packets and
packets with trailing data must receive no response. The cases also
check expiry, replay rejection, live updates, an existing TCP session across
direct loss, relay, recovery and creator shutdown, then management
recovery while connected, withdrawal and a fresh enrollment with the creator offline.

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

## Managed WAN paths

Use a disposable Linux container. Use `AXIS_MESH_USER=configured`
for an explicit userspace run. The default follows the normal engine policy.
The namespaces have no physical uplink. As in the three-member checks, the
harness runs the Mesh commands behind `xtrim create`, `invite` and `join`
(`accept` then `connect`), without installing boot services.

```sh
python3 lab/wan.py "$app"
for mode in v6 dual routed tcp reflexive remap member reverse rekey rekey-nat diagnostics idle roam hairpin ice multi turn; do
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
make -C axis/core -f ../../mesh/lab/offline.mk offline peer-scale
make -C axis/core -f ../../mesh/lab/offline.mk offline-model PROVERIF=proverif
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
