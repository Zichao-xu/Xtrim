# AXIS Mesh Linux PQ preview

Use fresh homes and issue new cards and a new signed network. All members
and the hub must upgrade together. Mesh format 4 requires AXIS E047 (wire 247).

One package supports trusted IPv4 LAN discovery and a self-hosted
hub with IPv4/IPv6 direct UDP paths and encrypted TCP relay fallback.
Use 2–17 nodes with one private IPv4
/32 per member. Use a dedicated test network. This preview does not
include automatic gateway mapping, TCP simultaneous open, ICE, TURN,
DERP, idle tests or peer relays.

Extract the archive for your architecture to a protected directory.
Keep the two symlinks. The single static executable runs Mesh by default
and the managed AXIS E047 tunnel engine when invoked as axis-tun.
Linux needs root for startup, TUN, procfs, a shell and iproute2.
No Python, pip, OpenSSH, external crypto library or database is required.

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
sudo ./axis-mesh up eth0 network
```

Ping the other tunnel address. Ctrl+C stops the tunnel. Resume with
`sudo ./axis-mesh up eth0`. Sign replacements into a new directory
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

Use this same package on all hosts. Create the same public cards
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
`sudo ./axis-mesh join wan` on each node. Ping the other tunnel address.
Omit wan on restart. Use separate homes for unrelated groups.
The administrator signature pins the hub's public key and addresses.
Rotate with a new hub home and a higher signed version for every node.

Use `join wan --relay-only` to disable direct UDP. Otherwise, optional
`--stun IPv4:PORT` flags query up to four trusted observers. This shares
your UDP address with them. Reports are diagnostic only. The hub sees
member addresses and traffic timing. AXIS encrypts tunnel traffic end
to end. The hub channel uses AXIS E047 over TCP
with ephemeral ML-KEM-768 and a required pair secret. ML-DSA-44 signs the public cards, the
administrator policy and both login proofs bound to AXIS CONF.

## Enrollment and trust

Start a new group with fresh homes on every host. Keep existing keys and
rollback records intact. Old Python, SSHSIG and TLS configurations cannot
join this preview. Verify each public card with its owner before signing.
A signature on a card proves possession of the signing key only.

The trusted administrator generates a different 256-bit secret per pair.
Each recipient gets its own ML-KEM-768 encapsulation and an AES-256-GCM
encrypted row of secrets. The administrator signs the entire roster and
all encrypted rows. Provision offline on a trusted machine. A compromised
issuer can impersonate members. The hub receives only its own row.

Each node derives separate tunnel and probe keys from its pair secrets
and the signed policy digest. AXIS E047 uses the tunnel key in its PSK slot.
UDP discovery and path checks use HMAC-SHA3-256. These keys rotate on a
new policy. They are separate from the session traffic keys. No large
signature travels in a UDP probe. This profile is experimental.

## Build

Run `make mesh` at the AXIS repository root with Zig 0.15.2, shasum and tar.
Both archives and SHA256SUMS are in mesh/native/build/pq/packages.
The build uses the core from the same checkout. See source/NOTICE for licenses.
