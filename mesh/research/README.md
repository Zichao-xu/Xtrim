# Offline allocation and defensive review

No code in this directory is loaded by Mesh or included in the Linux
archive. The gateway check creates its own empty network namespace.

## Allocation replay

Run `python3 research/allocation.py` to reproduce [4,000 synthetic
trials](synthetic.txt). The comparison unit is a match in an abstract
allocation sequence. It cannot establish a connection, simulate timing,
account for filtering or demonstrate additional direct AXIS sessions.

| Study | Comparison | Finding |
|---|---|---|
| Prediction | Repeat the observed step only after two equal changes | Perfect on the sequential fixture, one match in 1,000 shared trials and none on independent random assignments. |
| Multiple candidates | Fixed allowance of eight abstract choices per participant | 255 matches beyond stable reuse in the shared fixture. No additional random matches. |
| Birthday collisions | Independent sets of eight labels per participant, scored separately | Three additional intersections in 1,000 random trials. An intersection says nothing about bidirectional delivery. |
| Carrier allocation | Grouped replay of anonymous observations | The original synthetic run had no carrier samples. Synthetic shared allocation is a negative control for overconfident extrapolation. |

The stable baseline matches all 1,000 stable trials. Extra counts exclude
baseline matches and overlap across models. Network packets and bytes
sent by this program are both zero. See the separate native results below. To replay existing sanitized measurements
pass `--observations file.csv`. Each row has an anonymous alphanumeric group
and four consecutive normalized allocation labels in 0 through 64511.
Avoid host identities, subscriber identifiers and real endpoint records.

## Native measurements

Two routers on independent public IPv4 links each received a Binding
reply through the native STUN provider. Using those same connected sockets,
the field clients verified 75 and 79 E047 payloads. This checks two-way
traffic, not throughput, gateway mapping support or a full routed VPN.

One shared-address carrier link sent 64 markers to two public observers.
All 16 complete groups preserved the observed source port as the destination
port changed four times on one observer. Prediction added no matches.
A private-network control delivered 56 of 64 markers with ten complete
groups, also stable.

On a separate cellular access network, compare only marked test datagrams
seen at both the phone's cellular interface and the public receiver.
Each block used eight fresh sockets, each sending to four destination ports
on one observer. Of ten blocks across two observers, three had complete
ordered captures on both sides. Seven incomplete blocks were excluded,
including entire blocks missing a single packet. Capture omissions do
not establish network loss.

Across those 24 complete groups (16 and 8 per observer), the phone used
one private source address and port per group on the cellular side.
Each group reached the public receiver with four distinct source ports.
All 96 ports changed upstream of the phone. The same behavior occurred
in both complete blocks at the first observer. Neither reuse nor equal-step
prediction matched the fourth port. The fixed link already succeeded with
reuse. These two access networks do not establish a fleet success rate,
the number of subscribers per public address or behavior across all carriers.
Replay the [relative labels](carrier.csv) with
`python3 research/allocation.py --observations research/carrier.csv` from
the Mesh directory. Each group starts at zero. No raw endpoints are stored.

The [native lab](../lab/README.md#field-and-allocation-checks) runs the first
coordinated probe in both directions. It simulates a stable side and a
filtered side with synthetic allocation labels. Each label maps to an
owned loopback socket. A match requires both native authenticated replies
and two-way E047 traffic. Reuse tries the last observed label. Prediction
repeats a step observed twice, otherwise it reuses. The window tries reuse
and seven successors. The independent birthday comparison uses eight
guesses against eight random allocations including the original fourth
label. The budget is eight initial checks per side plus replies. Counts
include 36-byte requests and 68-byte replies, excluding IP, UDP and E047.

| Allocation | Trials | Reuse sessions | Extra predicted | Extra window | Extra birthday |
|---|---:|---:|---:|---:|---:|
| Stable | 1,000 | 1,000 | 0 | 0 | n/a |
| Sequential | 1,000 | 0 | 1,000 | 1,000 | n/a |
| Shared | 1,000 | 0 | 1 | 221 | n/a |
| Random | 10,000 | 0 | 0 | 0 | 8 |

On the shared fixture reuse, prediction and window cost 2,000, 2,002 and
9,442 datagrams respectively. Random birthday cost 160,016 datagrams
(5,761,088 payload bytes) against 20,000 for reuse. A repeat gained nine sessions at 160,018 datagrams. Random draws vary.
Gains overlap and cannot be added. This compares one coordinated round,
without subsequent reflexive checks, loss or relay fallback. No speculative
probing shipped up to v70. The later [port search](../connect/port_match.h) opens 256 ports at
one end and needs the other to keep its port. These results cannot predict field success.

## Field handoff

A macOS peer and an isolated Linux arm64 router peer ran the native E047
userspace tunnel with disposable credentials. The test adapter selected
the outer UDP socket per interface. It passed encrypted packets over local
Wi-Fi, then a phone's USB cellular connection to the public interface,
then Wi-Fi again. The wired management route stayed in place. Both
paths were reachable before the switch. The fixture tests session recovery
with an explicit path change, not automatic link selection or radio setup.

Each run used one TCP connection, 100 numbered 512-byte echoes and a
45 ms pause between echoes. Switch after echoes 25 and 65. Measure the
time between the last verified echo before the switch and the first
after it, including the pause and network round trip.

| Run | Wi-Fi to cellular | Cellular to Wi-Fi | Correct echoes |
|---|---:|---:|---:|
| Both peers initiated at startup | 116.36 ms | 104.33 ms | 100/100 |
| Only the client initiated | 119.97 ms | 549.05 ms | 100/100 |

The first run installed two keys per side. In the second, the server
learned its endpoint from the client. Both ends installed one key each,
and the only handshake packets were before the first switch. The largest
second-run echo gap was 549.05 ms. These are individual observations.
Kernel-mode handoff and other platforms were not tested here.

## Defensive review

### ICMP and pwnat

The [historical pwnat project](https://github.com/samyk/pwnat) depends
on particular handling of ICMP and address translation. [RFC 5508](https://www.rfc-editor.org/rfc/rfc5508.html)
describes state checks and translation of errors. Device policy and
mapping state vary. Compatibility with a specific router is unknown.
Do not infer peer identity from control messages. Preserve legitimate
network error reporting and reject unsolicited forwarding. The lab policy
keeps local ICMP separate from forwarded traffic. Mesh uses no raw ICMP
signalling or pwnat provider.

### Protocol helpers

SIP, H.323 and FTP helpers can authorize secondary flows through related
state. Exposure depends on helper assignment and the forwarding policy.
See the [Red Hat firewall guide](https://docs.redhat.com/en/documentation/red_hat_enterprise_linux/9/pdf/configuring_firewalls_and_packet_filters/red_hat_enterprise_linux-9-configuring_firewalls_and_packet_filters-en-us.pdf)
and the [Armis review](https://www.armis.com/research/nat-slipstreaming-v2-0/).
Mesh requires none of these helpers. Keep unused helpers disabled, scope
necessary assignments to trusted services and review permitted related
traffic. Lab kernel configuration offered all three as modules. The
fixture assigned none. A read-only field check found helper assignments on two of
four routers, including SIP and FTP on one. No matching assignments were
seen on the other two. No exploit traffic was sent. Neither configuration
nor module availability establishes exploitability.

### NAT Slipstreaming

This class involves browser-originated traffic and application gateways,
including SIP and H.323. Browser restrictions and gateway controls are
independent mitigations. [Mozilla's change record](https://bugzilla.mozilla.org/show_bug.cgi?id=1674735)
documents an early restriction. [PAN-SA-2021-0002](https://security.paloaltonetworks.com/PAN-SA-2021-0002)
distinguishes product status from mitigation options and identifies
historical browser fixes including Firefox 85. Keep supported clients
updated and check relevant vendor advisories. The lab confirmed absence
of helper rules and active expectations. No production browser or
appliance was inspected. No exploit traffic was generated.

### Netfilter expectations

An expectation describes a related flow that may arrive later.
[Linux 5.19 documentation](https://www.kernel.org/doc/html/v5.19/networking/nf_conntrack-sysctl.html)
describes the older automatic assignment setting. Check the
[current interface](https://docs.kernel.org/networking/nf_conntrack-sysctl.html)
and actual policy on each kernel. An absent switch is inconclusive alone.

Run `sudo sh research/check-gateway.sh` in a disposable Linux guest with
nftables, conntrack-tools and unshare. The isolated kernel 7.0.0-48-generic
check found input and forward default drop, no explicit helper or
expectation rules, no legacy assignment switch and zero live expectations.
This is a fixture snapshot. It does not certify the host or any router.
