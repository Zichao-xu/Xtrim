# Native Linux checks

Run as root inside a disposable Linux VM with TUN, iproute2, ping, util-linux,
nftables and Python 3.10+ for the test harness. Extract the matching Mesh archive
first. Keep its private axis-tun link next to the executable.

```sh
app="$PWD/axis-mesh/axis-mesh"
python3 native/interop.py "$app"
python3 lab/three.py "$app"
python3 lab/three.py "$app" --live
python3 lab/wan.py "$app"
for mode in dual v6 reverse remap reflexive roam diagnostics hairpin; do
    python3 lab/wan.py "$app" "--$mode" || exit 1
done
```

Run the live roster case once without the AXIS module and again with the
matching driver loaded in the disposable VM. It checks the TCP stream and
both handshake timestamps during signed host-route changes. The last
two lines show the actual data path.

For the additional WAN cases, use iproute2 with tc/netem, coturn, OpenSSL
for the fixture certificate, conntrack-tools and miniupnpd with nftables,
IGD v2 and the IGD v1 mode switch. Set UPNP_ROOT to the installation
prefix containing etc/miniupnpd/nft_init.sh and usr/sbin/{miniupnpd,conntrack}.
Set TURNSERVER to the absolute path of the coturn executable.
These tests run as root and create temporary network namespaces. Use a
disposable guest with no route from the test networks to external hosts.

```sh
for mode in multi igd1 upnp pmp pcp auto recovery nested idle tcp ice turn member; do
    python3 lab/wan.py "$app" "--$mode" || exit 1
done
```

The lab uses a real gateway daemon and checks traffic from a second
network. A lease alone never establishes connectivity. The TURN case
checks server logs for two zero-lifetime refreshes. The idle case reports
an hourly estimate based on the observed test window. These tests do
not establish real-network or physical router compatibility.

## Managed invitation tests

Use the same disposable guest with no physical uplink in the test namespaces.

```sh
python3 lab/three.py "$app" --managed
python3 lab/three.py "$app" --managed-v6
python3 lab/wan.py "$app" --invite-nat
python3 lab/wan.py "$app" --invite-remap
python3 lab/wan.py "$app" --invite-hints
```

The hints case runs local STUN and MQTT fixtures without internet access.
It checks a wrong transaction, conflicting ports, a split exit with one
port-preserving mapping, one missing observer,
an unavailable first broker,
the STUN-only negative control and a corrupt encrypted hint before the
valid frame. Start the inviter tunnel 16 seconds after its peer to cross
the first lease boundary. Both filtering NATs must pass UDP admission and application
traffic. The test stops both fixtures before 100 TCP echoes.

Both three-member cases require nftables inside the isolated guest.
The first joining member must use UDP over IPv4 or IPv6 respectively.
The dual-stack case also keeps a live TCP flow across IPv4 loss, IPv6
fallback and return to IPv4. The test blocks its admission TCP and drops every 41st incoming UDP
admission datagram. The second joining member must fall back to TCP.
Counters must show real drops. Invalid tags, truncated packets and
packets with trailing data must receive no response. The cases also
check expiry, replay rejection, live updates, an existing TCP session across
direct loss, relay, recovery and creator shutdown, then management
recovery while connected, withdrawal and a fresh enrollment with the creator offline.

Both WAN cases begin with fresh homes on different private subnets.
Unsolicited incoming traffic is dropped. The initial unassisted invitation
must fail without membership. In a separate group, a reachable volunteer
creates the group, admits the first NATed member by invitation and offers
invitation forwarding. That member restores management from the locked
backup with its local roster. Only its invitation crosses to the second
NATed member. A corrupted bearer must leave the offer usable.
The helper is an existing member on the isolated transit network.
Neither NATed endpoint gets a path option or preloaded roster.

The first WAN case stops the volunteer after authenticated direct
checks. The second uses different UDP source mappings by destination
port and fully random TCP source mappings. It requires member relay logs
on both ends and rejects a direct result. Both cases verify at least
100 matching 1024-byte application echoes on one TCP connection.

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

For driver testing load the matching module in a disposable Linux guest
with iproute2, bridge, ping, unshare and a private /run/axis. Run
`bash mesh/lab/managed-scale.sh BINARY PATH_TO_AXIS_KCTL` as root. It
uses 101 independent homes and network namespaces on an isolated star,
one signed directory, automatic pairing and two-way traffic on each edge.
Counters are checked after all edges carry traffic because slot allocation
follows handshake completion order. To test raw slot boundaries separately,
run `bash /path/to/mesh/lab/kernel-slots.sh` in the built Linux kmod
directory. Unload the test module after both tests.
