# AXIS Mesh audit

## Per-item status

Native Mesh has **39 of 39 native implementation checks**
and **4 of 4 defensive reviews** complete. The [milestones](#project-milestones)
are counted separately. The [Python results](https://github.com/Zichao-xu/AXIS-mesh/blob/2e8cfc9/AUDIT.md#historical-python-results) are retained for comparison.

The checklist below records historical results. The [format 7 lab](#format-7-lab)
covers the current [D017](https://github.com/Zichao-xu/AXIS/blob/main/docs/kb/decisions/D017-one-way-to-form-a-network.md)
admission and paths. Earlier WAN and LAN results used the retired hub,
seeds and beacons (commit 2843a71). See also the [field and controlled
trials](research/README.md#native-measurements). The fleet-wide success target
remains unverified.

| Item | Mesh status | Native evidence or remaining check |
|---|---|---|
| Public IPv4 | implemented | Two independent public routers exchanged native E047 traffic on their STUN sockets. |
| IPv6 | implemented | WAN `--v6` carried the stream on IPv6 alone. The lab checked IPv6 packet counters. |
| Local network | implemented | The LAN lab verified bidirectional traffic on all three pairs, restart and address change. |
| Multiple interfaces, addresses, and uplinks | implemented | WAN `--multi` disabled the selected interface. Both peers received AXIS traffic on the other interface and kept the TCP session after seed shutdown. |
| UPnP IGD v1/v2 | implemented | WAN `--igd1` and `--upnp` checked WANIPConnection versions 1 and 2, gateway DNAT and external peer traffic. |
| NAT-PMP | implemented | WAN `--pmp` verified a gateway-assigned endpoint with the other peer. |
| PCP | implemented | WAN `--pcp` used a nonce-bound MAP request and the returned endpoint and lifetime. |
| Mapping lease management | implemented | WAN `--pcp` renewed before expiration. Explicit mapping cases checked DNAT removal after shutdown. |
| Mapping failure and recovery | implemented | WAN `--recovery` deleted both the rule and connection tracking state, then verified withdrawal, renewal and external traffic. |
| Mapping verification through nested NAT | implemented | WAN `--nested` retained the working relay and rejected the inner gateway address despite a valid inner rule. |
| STUN | implemented | [STUN](connect/stun.c) and [direct traffic](connect/paths.c) share the IPv4 UDP socket. WAN `--dual` checked the report. |
| Multiple observers | implemented | WAN `--dual` used two isolated observer networks. Three replies differed and one was missing. |
| NAT mapping behavior | implemented | WAN `--dual` varied destination IP and port separately and verified both changes. |
| NAT filtering behavior | implemented | WAN `--diagnostics` held the mapping fixed and tested the original source, a different port and a different IP. Both clients detected the two independent changes. |
| Hairpinning | implemented | WAN `--hairpin` verified the shared external address, both translated forwarding directions and a live TCP flow after hub shutdown. |
| CGNAT and nested NAT | implemented | WAN `--pcp` and `--nested` compared gateway and external addresses. A mismatch suggests another translation layer. It cannot establish carrier ownership. |
| UDP reachability | implemented | WAN `--diagnostics` distinguished unseen outbound packets, blocked return and confirmed round trips. The same TCP flow then used authenticated direct UDP. |
| NAT mapping lifetime | implemented | WAN `--idle` observed a return at 5 s and none at 15 s with a 9 s timeout. The surviving interval set a 2.5 s probe period. |
| UDP hole punching | implemented | Default WAN run switched from blocked UDP to direct traffic between two NATs. |
| TCP simultaneous open | implemented | WAN `--tcp` counted SYNs, checked the authenticated connection at both ends and kept the stream after hub shutdown. |
| ICE candidate gathering and connectivity checks | implemented | WAN `--ice` exchanged restricted UDP candidates, verified the selected pair and delivered tunnel traffic without the seed. |
| Peer-reflexive candidate discovery | implemented | WAN `--reflexive` verified the new source port. Only that port carried AXIS data. |
| IPv4 and IPv6 racing | implemented | WAN `--dual` used IPv4 while IPv6 stalled, then switched to IPv6 and back. |
| NAT port allocation prediction | implemented | Native lab measurement only. Equal-step prediction gained 1,000 sequential sessions and one shared session per 1,000 trials. |
| Multiple candidate ports | implemented | Native lab measurement only. Eight guesses gained 221 shared sessions in 1,000 trials, including 442 reply datagrams. |
| Birthday-paradox hole punching | implemented | Native lab measurement only. Eight extra sessions in 10,000 independent random trials at 160,016 datagrams. |
| CGNAT port allocation research | implemented | [Carrier measurements](research/README.md#native-measurements) found 16 stable groups on one link and 24 changing groups on cellular. Equal-step prediction added no matches. |
| ICMP and pwnat | reviewed | [Defensive review](research/README.md#icmp-and-pwnat) covers assumptions, filtering and exposure. |
| ALG abuse | reviewed | [Defensive review](research/README.md#protocol-helpers) covers helper assignment and mitigations. |
| NAT Slipstreaming | reviewed | [Defensive review](research/README.md#nat-slipstreaming) covers advisory scope and mitigation checks. |
| Netfilter connection tracking and expectations | reviewed | [Defensive review](research/README.md#netfilter-expectations) records helper policy and isolated checks. |
| NAT keepalive | implemented | WAN `--idle` paused application traffic for 6.5 s and checked the same session. The client counts sent path checks and extrapolates hourly payload cost. |
| Endpoint roaming | implemented | WAN `--roam` authenticated the new gateway address while TCP stayed active. |
| Connection migration | implemented | WAN `--dual` checked the live stream and both handshake timestamps on family changes. |
| Dynamic re-punching | implemented | The default WAN run blocked direct UDP, verified relay fallback and restored direct traffic. |
| Session recovery after a network change | implemented | [Field handoff](research/README.md#field-handoff) kept the same inner TCP connection over Wi-Fi, USB cellular and Wi-Fi again. The single-initiator run installed one key per side. |
| Multipath racing | implemented | WAN `--dual` measured the switch to IPv6 within 3.67 s under IPv4 delay. |
| Path quality measurement | implemented | [Path selection](connect/paths.c) tracks smoothed RTT, probe loss and consecutive misses. The dual-stack test replaced delayed and blocked paths. |
| Relay-to-direct migration | implemented | The default WAN run measured a 30.51 ms maximum transition gap and 12 of 12 ping replies. |
| TURN | implemented | WAN `--turn` used authenticated UDP allocations at both ends. Direct host-to-relay traffic was blocked. |
| Trusted member relay | implemented | WAN `--member` blocked A–B UDP and stopped the hub. Both ends received ciphertext via C, listening only on its signed tunnel address. |
| Reverse tunnel | implemented | WAN `--reverse` carried the bidirectional stream using outbound TCP only. |
| Temporary relay and automatic release | implemented | WAN `--turn` checked no allocation before demand, then confirmed two zero-lifetime refreshes at coturn after native direct recovery. |

## Format 7 lab

The [Linux harness](lab/README.md#managed-wan-paths) uses isolated network
namespaces in privileged x86-64 containers with the userspace engine.
Each recipient redeems a fresh invitation. No roster is copied between
homes. For path changes the same TCP connection must keep returning
the original payload, and both engine handshake timestamps must stay
unchanged except during intentional rekey.

On `92bb931`, all 28 [WAN cases](lab/wan.py) passed in the specified topologies:
three invitation cases plus the default and 24 path options. The default
kept 10 of 10 ping replies and measured a 25.39 ms maximum echo gap
during the relay-to-direct switch. The restricted and extra-mapping relay
cases each kept both member streams through 185 s of traffic, with no
path loss at the volunteer and renewed endpoint sessions.
The offline interop, managed IPv4, managed IPv6, offline redemption and
exit cases also passed. These are container results only.

The [101-member run](lab/README.md#managed-scale) uses 100 one-use
invitations with all joined members online. The full-network time includes
creation, admission, signed roster propagation and all 100 handshakes per
engine. It excludes namespace setup and the subsequent ping sweep.

| Run | Last admission | Full network | First replies | Recovered on retry | Unanswered | Mean RSS per member (range), KiB |
|---|---:|---:|---:|---:|---:|---:|
| Single probe | 230.91 s | 255.88 s | 10,096/10,100 | No retries | 4 | 7,584.6 (6,684–8,248) |
| Fresh run with retries | 225.43 s | 252.81 s | 10,098/10,100 | 2/2 | 0 | 7,558.1 (6,608–8,232) |
| Relay fix (`92bb931`) | 233.76 s | 259.88 s | 10,099/10,100 | 1/1 | 0 | 7,557.8 (6,592–8,016) |
| Shared UDP buffers | 241.47 s | 267.88 s | 10,100/10,100 | None needed | 0 | 7,668.7 (6,628–9,892) |

The retry limit is three probes per direction. First-pass results use
the exit status of a single ping with a 0.4 s wait. On `92bb931` the one
miss had a matching reply at 474.94 ms, before its retry. Both members
had zero receive overflows. Earlier runs lack packet timing. RSS sums
Mesh and its engine after probing, counting shared pages in each process.
It excludes socket buffers. These are single runs on a shared four-core
host with different monitoring overhead.

**UDP receive queues.** On `92bb931` the namespace counters recorded
7,065 receive overflows across 20 members through setup. During the
sweep, 14 members added 499. Matching the per-socket deltas to the sweep
isolated all 499 to the shared IPv4 Mesh socket. For one member the
socket delta of 66 included 38 before the sweep. All 14 had hundreds of
milliseconds of runnable time waiting for CPU near the drops. The
counters do not identify the payloads. The roster socket also overflowed
during setup and gets replaced on roster changes.

Linux charged 960 bytes for a small virtual Ethernet datagram and
2,304 for a full HELLO. The default 212,992-byte queue held only 92 of
100 HELLO-sized packets without a read. With the receiver paused, a lab
sender delivered 100 sets of four synthetic datagrams (36, 68, 119 and
1,232 bytes) over the isolated link. The old client dropped 236 of 400.
The new client queued all 400 in 518,400 bytes.

Both [shared receivers](connect/paths.c) request one existing roster
window of maximum wire payloads per remote slot, including future joins.
The lab kernel reported a 985,600-byte limit for a 492,800-byte request.
Larger defaults are retained. Host limits and per-peer sockets are
unchanged. Other operating systems can cap the request. These limits
bound queue memory. Sustained throughput was not measured.

The [scale regression](lab/managed.py) recorded zero receive overflows
in all 101 namespaces during both setup and probing. Sampled queues
reached 281,280 bytes on the outer socket and 536,640 on roster sync
during setup. All 10,100 first probes returned, the slowest in 370.40 ms.
The ICMP observer saw all four events per direction with no capture drops.
The run took 8.00 s longer and averaged 110.9 KiB more RSS per member
than `92bb931`. Monitoring differed between runs, so the comparison
cannot isolate a setup-time or memory cost of the change. The same
binary also passed offline interop, all three managed cases, exit and
the default, reverse and idle WAN cases.

A dynamic bridge exhausted the shared neighbor cache during earlier trials.
Even a ping between virtual Ethernet interfaces returned ENOBUFS. The
fixture now pins virtual Ethernet neighbors in its namespaces. It leaves
host limits unchanged and supplies no Mesh endpoints or signed records.

**Matched 101-member runs.** Each run used a fresh privileged Linux
container on the same shared four-core host, the same image and the
userspace engine. Both builds ran the same instrumented `2a18ac0`
scale harness without packet capture. Only the client binary changed.
The baseline completed the sweep but failed the overflow assertion.

| Run | Build | Admission (s) | Full network (s) | First replies | Final failures | Overflows, setup / sweep |
|---|---|---:|---:|---:|---:|---:|
| 1 | `92bb931` | 227.75 | 250.41 | 10,098 | 0 | 9,970 / 15 |
| 2 | `2a18ac0` | 234.15 | 254.48 | 10,098 | 0 | 0 / 0 |
| 3 | `2a18ac0` | 226.80 | 240.85 | 10,100 | 0 | 0 / 0 |

Each sweep covered 10,100 directions. Memory below is in KiB per
member after the sweep. Six `smaps_rollup` snapshots of Mesh and its
engine, two seconds apart, give mean RSS and PSS. PSS apportions shared
pages. The socket column is the time-weighted mean of cgroup v2
`memory.stat` → `sock` over the same interval, divided by 101. Sampling
targeted 250 ms throughout each run. This counts charged buffers across
the container and excludes other kernel allocations such as socket
metadata. Sampled maxima can miss short bursts.

| Run | RSS | PSS | Socket buffers | RSS + buffers | PSS + buffers | Setup / sweep buffer maxima |
|---|---:|---:|---:|---:|---:|---:|
| 1 | 7,569.2 | 6,786.0 | 422.4 | 7,991.7 | 7,208.4 | 439.8 / 448.0 |
| 2 | 7,594.6 | 6,853.6 | 422.1 | 8,016.7 | 7,275.7 | 437.2 / 448.0 |
| 3 | 7,452.6 | 6,711.6 | 422.1 | 7,874.6 | 7,133.6 | 428.4 / 446.0 |

The two fixed runs averaged 247.7 s against 250.4 s for the baseline.
Their first RSS snapshots averaged 7,506.9 against 7,528.6 KiB per member.
With shared pages apportioned and buffers included, the mean changed by
−3.8 KiB per member (−0.05%). Both time and memory varied more between
the fixed runs than between build means. One baseline followed by two
fixed runs cannot establish a small cost or speedup. The earlier increases
did not repeat consistently. Run 2 also had two first-pass timeouts
without any receive overflows. All four timeouts across runs cleared on
the first retry.

In a separate control, raising the receive limit on 20 empty UDP sockets
left the buffer charge at zero. Queuing 4,000 datagrams raised it to
9,256,960 bytes and closing the sockets returned it to zero.

**Member relay regression.** On `9a77f25`, allowing the idle sampler its
own UDP mapping let each endpoint slow its probes to 2.5 s and then 7.5 s.
Only sending a probe reset its three-reply budget. The volunteer still
probed every 350 ms. When a volunteer probe arrived just before the
endpoint verified its own challenge, the next send moved out but the
first reply had already used part of the budget. A timed trace showed
the next two replies, then two suppressed replies and expiry of the
volunteer's 1,050 ms deadline. With no added delay, the original TCP
stream stopped after 2,304 echoes in 50.05 s, before scheduled rekey.

The [path handler](connect/paths.c) now allows three replies per normal
350 ms interval independently of outbound probes. An incoming probe can
still wake a backed-off path. Only verified replies renew reachability.
The new `--rekey-nat` test caught path loss on the old binary with the
same 60 ms delay used for the simultaneous-open test. Without added
delay, the corrected binary returned 8,582 matching echoes over 186.19 s.
Both endpoint handshakes advanced and neither member stream reconnected.

### Rerun on the ported branch

The measurements above predate the merge of public discovery and on-link
search. On 2026-12-23 the same lab ran on the ported code, userspace
engine. All 28 WAN cases, offline interop, the three managed cases and
exit passed in privileged x86-64 containers without external network.
The unported client failed `--rekey-nat` after 21 s, when the volunteer lost
one endpoint. The ported client kept both streams for the full 185 s.
The managed and exit cases also passed on the Linux ARM64 kernel path.

The 101-member case ran on two Linux ARM64 guests (four CPUs, 4 GiB each) on
one host. Every run converged and every direction replied within two attempts:

| Client | Full network (s) | First replies | Overflows, setup / sweep | Mean RSS (KiB) |
|---|---:|---:|---:|---:|
| Before the port | 242.59 | 10,091/10,100 | 23,553 / 1,306 | 7,443.4 |
| Ported, run 1 | 207.16 | 10,100/10,100 | 18 / 0 | 6,491.4 |
| Ported, run 2 | 242.81 | 10,097/10,100 | 0 / 0 | 7,223.9 |
| Ported, run 3 | 238.64 | 10,100/10,100 | 407 / 0 | 6,948.7 |
| Ported, run 4 | 225.19 | 10,100/10,100 | 0 / 0 | 6,914.4 |

**Runs 1 and 3 fail the zero-overflow assertion.** The larger queues reduce
setup loss but do not eliminate it. All drops were on the creator. In run 3,
one-second socket samples showed them only on its roster sync socket, whose
queue reached 785,280 of 985,600 bytes. Sampling saw about half of the drops
because roster changes replace that socket. Why the creator falls behind is
not established. The run before the port shared the host with run 2, and
runs 3 and 4 ran together, so times and memory are not comparable.

Offline interop needs `AXIS_INVITE_STUN` and `AXIS_HINT_MQTT` set empty in a
guest without DNS. Otherwise resolving the public servers exceeds a 5 s test
limit, before and after the port.

Differences from the historical checklist:

- The relay is a consenting member. `--reverse` checks outbound TCP to its
  signed address over UDP tunnels. It cannot establish reachability on
  a network that blocks all outer UDP.
- `--dual` forces IPv4 loss and recovery. The current client prefers live
  IPv4, so the former delay-based IPv6 win is historical.
- `--diagnostics` checks blocked outbound observation, blocked return,
  confirmed return and an alternate source port. The member observer
  has no alternate source IP control. `--dual` separately varies the
  destination IP and port for STUN.

## What runs, and which networks meet

"Implemented" above means that the native client once passed the stated test, mostly in
containers. It does not mean that a device uses the item by default, nor that it was met in
the field. The 47 checks are not 47 ways to punch a hole: eight are milestones and defensive
reviews, eight observe, and four are relays.

| Section | Items | By default | Field evidence |
|---|---:|---|---|
| A Native reachability | 4 | Yes | Public IPv4, LAN |
| B Port mapping | 6 | No, needs `allow-mapping`. Useless behind a provider's own NAT | None |
| C Observation | 8 | STUN and several observers. Filtering and idle lifetime need a member that helps | STUN on two carrier networks and one home line |
| D Coordinated traversal | 5 | UDP punching, peer-reflexive sources and family racing. ICE needs `--ice-net`, TCP simultaneous open needs a relay channel | UDP punching, see below |
| E Prediction and probability | 4 | Only the [port search](connect/port_match.h), a one-sided birthday search. Prediction stays in the lab | One phone on a cellular network to one home line, neither with a public address |
| G Path lifecycle | 8 | Yes | Wi-Fi to cellular handoff of an earlier format |
| H Relays | 4 | No, needs a credential or a consenting member | None |

`sh mesh/tests/connect.sh --matrix` joins two members over every pair of these networks. They
know no address of each other. The [simulator](tests/nat.h) has no loss, delay or limit on a
provider's flows, so its times are lower bounds and its success is no field result.
Cells show the median and slowest time until both ends held the path, the worse of two runs of
ten. "None" ended after 60 s.

| | A | B | C | D | E | F | G | H | I | J |
|---|---|---|---|---|---|---|---|---|---|---|
| **A** public address | 0.6 / 0.7 s | 0.6 / 0.6 s | 0.6 / 0.8 s | 0.6 / 0.8 s | 0.6 / 0.7 s | 1.1 / 1.3 s | 1.0 / 1.1 s | 1.0 / 1.1 s | 1.0 / 1.0 s | none |
| **B** fixed port, admits anyone |  | 0.6 / 0.6 s | 0.6 / 0.7 s | 0.6 / 0.7 s | 0.6 / 0.6 s | 1.3 / 1.3 s | 1.0 / 1.0 s | 1.0 / 1.1 s | 1.0 / 1.0 s | none |
| **C** fixed port, admits known addresses |  |  | 0.6 / 0.7 s | 0.6 / 0.7 s | 2.1 / 2.1 s | 1.4 / 3.2 s | 1.0 / 1.1 s | 1.1 / 1.1 s | 1.0 / 1.0 s | none |
| **D** fixed port, admits known ports |  |  |  | 0.6 / 0.6 s | 2.1 / 2.2 s | 2.1 / 15.4 s | 1.6 / 3.7 s | 4.7 / 10.8 s | 1.8 / 2.9 s | none |
| **E** fixed port, address by destination |  |  |  |  | 1.3 / 1.4 s | 2.4 / 44.2 s | 1.6 / 5.3 s | 4.3 / 10.7 s | 1.9 / 3.1 s | none |
| **F** next port for every destination |  |  |  |  |  | 1.1 / 1.2 s | none | none | none | none |
| **G** random port for every destination |  |  |  |  |  |  | none | none | none | none |
| **H** random port and address by destination |  |  |  |  |  |  |  | none | none | none |
| **I** own counters for every destination |  |  |  |  |  |  |  |  | none | none |
| **J** no UDP |  |  |  |  |  |  |  |  |  | none |

36 of 55 pairs always met and 19 never did. v70 met in 20. Two gaps remain:

- **Both ends change ports, and one cannot be predicted (G, H or I with F, G, H or I).** Each end
  would have to guess the other's port at the same time. The log line of the member says so. F with F meets by
  [appointment](connect/port_match.h): each end measures its counter and announces the port it is
  about to get. Ten attempts on a real home line got the announced port every time. Two real
  networks of this kind have not met yet.
- **No UDP at one end (J).** The table simulates UDP alone. [Direct TCP](connect/tcp_match.h) meets
  if the other end keeps its port: `wan.py --no-udp` passed 7 of 7 runs in 5.9 to 7.1 s on Linux,
  where v70 fails, and a phone without UDP reached a home line in 3 of 3.

### Cautious networks

UPnP is not used by default, and every filtering network above already drops what was not asked
for, so neither a router without UPnP nor an ordinary firewall changes the table. Further limits,
twenty attempts each, on D with D, F with F, E with G, and E with I (a home line and a phone):

| Limit | D, D | F, F | E, G | E, I |
|---|---:|---:|---:|---:|
| 600 UDP flows a member | | 19 | 15 | 20 |
| 300 UDP flows | | 17 | 14 | 17 |
| 100 UDP flows | | 0 | 4 | 3 |
| Blocked after 1000 ports at one address | 20 | 20 | 19 | 20 |
| Blocked after 200 ports | 20 | 18 | 10 | 9 |
| Blocked after 50 ports | 20 | 8 | 0 | 3 |

Silent UDP flows that close after 3 s changed nothing in ten attempts on D, D and F, F and E, G.
F with F met in 19 of 20 when other customers took 300 ports a second, and in 13 at 1000.

The limits are round numbers, not measurements of a product. Run them with `MATRIX_FLOWS`,
`MATRIX_PORTS`, `MATRIX_IDLE`, `MATRIX_OTHERS` and `MATRIX_BROKER_MS`.

Not met at all: a network that passes only ports 80 and 443. The exchange needs TCP 1883, and
neither preset broker takes MQTT or WebSocket on 80 or 443. The same holds for a mandatory proxy.
A network whose DNS hides the service names works once they have resolved anywhere, because
every platform keeps the last real addresses in `last-services`.

## Project milestones

Historical native checklist · **47/47 checked** · **0 open**. Track the [automatic Mesh
preview](native/MANAGED.md#coverage) separately.
Historical item 45 was retired. The existing trusted member relay is
counted once. The original audit covered 44 technical items.

| Scope | Checked | Open |
| --- | ---: | ---: |
| Project milestones | 4 | 0 |
| Native implementation | 39 | 0 |
| Defensive reviews | 4 | 0 |

The [per-item audit](#per-item-status) records the evidence and remaining
work. The [Linux arm64 VM runs](https://github.com/Zichao-xu/AXIS/blob/main/docs/HANDOFF.md) cover live signed edits
with both data paths and 22 WAN cases. The [field checks](research/README.md#native-measurements) cover
public IPv4, STUN, two carrier access networks and Wi-Fi to cellular handoff. Section E counts completed
measurements. Its experiments are excluded from release binaries, except the
[port search](connect/port_match.h). See [what runs](#what-runs-and-which-networks-meet).

- [x] [Review all 44 checklist items](AUDIT.md) against AXIS and CustHub source and record reuse opportunities and gaps.
- [x] Repeat the [three-node baseline](lab/baseline.txt) on E047. Add C, replace its prefix and revoke it while A and B keep one TCP connection and both handshake timestamps.
- [x] Repeat the [shared-interface test](lab/shared.txt) with a signed native policy. Add C, change its prefixes in place, revoke it and readmit it without interrupting A–B.
- [x] Validate provider behavior on real routers and independent networks.

## Implementation checklist

Check a feature only after the native client passes the stated test.
Partial work, inherited code and Python-only results stay open. Section F
tracks [defensive reviews](research/README.md) separately from runtime features.

### A. Native reachability

- [x] **Public IPv4.** Exchange bidirectional AXIS traffic between peers with public IPv4 addresses.
- [x] **IPv6.** Exchange AXIS traffic over native IPv6, including when both peers are on IPv6-only networks.
- [x] **Local network.** Discover peers offline and carry bidirectional AXIS traffic between all three pairs on an isolated IPv4 LAN.
- [x] **Multiple interfaces, addresses, and uplinks.** Gather candidates per interface and route. Disable the active uplink and verify that another interface can carry traffic.

### B. Explicit port mapping

- [x] **UPnP IGD v1/v2.** Create a mapping on each IGD version and verify it independently with an external peer.
- [x] **NAT-PMP.** Request a mapping from a supported gateway and verify the assigned external endpoint.
- [x] **PCP.** Request a MAP lease from a supported gateway and verify it using the assigned endpoint and lifetime.
- [x] **Mapping lease management.** Renew a short lease before expiry and remove the mapping when it is released.
- [x] **Mapping failure and recovery.** Reboot the router or clear the mapping. Withdraw the stale candidate and verify the replacement externally.
- [x] **Mapping verification through nested NAT.** Check from beyond the outer NAT. Reject an inner mapping that cannot carry traffic from the external peer.

### C. Network observation

- [x] **STUN.** Learn the observed IP address and port from the UDP socket used for AXIS traffic.
- [x] **Multiple observers.** Compare observations from independent networks and record disagreement or missing replies.
- [x] **NAT mapping behavior.** Measure whether the external mapping changes with destination address or port.
- [x] **NAT filtering behavior.** Measure which remote addresses and ports can send back to an existing mapping. Record this separately from mapping behavior.
- [x] **Hairpinning.** Check whether devices on the same LAN can reach the gateway's public endpoint.
- [x] **CGNAT and nested NAT.** Compare gateway and external observations against known topologies. Record suspected layers separately from confirmed ones.
- [x] **UDP reachability.** Measure outbound and inbound UDP independently and verify results with authenticated bidirectional traffic.
- [x] **NAT mapping lifetime.** Measure an idle mapping's observed lifetime and use the result to set the keepalive interval.

### D. Coordinated traversal

- [x] **UDP hole punching.** Coordinate probes from both tunnel sockets and carry AXIS traffic directly between two NATed peers.
- [x] **TCP simultaneous open.** Verify simultaneous open between authorized peers and exercise the resulting TCP candidate with AXIS traffic.
- [x] **ICE candidate gathering and connectivity checks.** Collect ICE candidates, validate candidate pairs, and show which authenticated pair carried data.
- [x] **Peer-reflexive candidate discovery.** Verify a previously unknown source port on the advertised IPv4 address before sending AXIS traffic.
- [x] **IPv4 and IPv6 racing.** Start checks on both address families. Verify that a stalled family does not hold up a usable path.

### E. Predictive and probabilistic traversal

- [x] **NAT port allocation prediction.** Measure prediction accuracy and additional direct connections against the standard traversal baseline.
- [x] **Multiple candidate ports.** Measure additional successes and packet cost under a fixed per-peer probe budget.
- [x] **Birthday-paradox hole punching.** Measure incremental success and cost for this method separately from other multiport probes.
- [x] **CGNAT port allocation research.** Measure repeatability across authorized carrier test networks and record when prediction is ineffective.

### F. Defensive research

- [x] **ICMP and pwnat.** Document historical compatibility, filtering assumptions, exposure, and mitigations.
- [x] **ALG abuse.** Document affected protocol helpers, exposure conditions, supported configurations, and mitigations.
- [x] **NAT Slipstreaming.** Review published advisories and record affected configurations and verified mitigation status.
- [x] **Netfilter connection tracking and expectations.** Document expected helper behavior on supported versions and check defensive configurations.

### G. Path lifecycle

- [x] **NAT keepalive.** Keep an idle path usable and measure packets and bytes required per hour.
- [x] **Endpoint roaming.** Change the peer's external address or port and authenticate its new endpoint.
- [x] **Connection migration.** Move a live flow to another validated path while preserving the AXIS session and peer identity.
- [x] **Dynamic re-punching.** Invalidate an active direct path and verify that peers initiate fresh traversal checks automatically.
- [x] **Session recovery after a network change.** Switch a peer between Wi-Fi and cellular. Measure interruption and verify that the same inner flow resumes.
- [x] **Multipath racing.** Run candidate checks concurrently, select a verified path, and measure switching under changing link conditions.
- [x] **Path quality measurement.** Measure RTT, loss, and stability and verify that a degraded path can be replaced.
- [x] **Relay-to-direct migration.** Move a live flow from a relay to a verified direct path and measure interruption and packet loss.

### H. Fallback connectivity

- [x] **TURN.** Carry AXIS ciphertext through TURN when direct connectivity is unavailable.
- [x] **Trusted member relay.** Route through a consenting member after the initial seed goes offline, including when the member has no public listener.
- [x] **Reverse tunnel.** Establish a path through an authorized outbound connection and verify bidirectional AXIS traffic.
- [x] **Temporary relay and automatic release.** Acquire a relay on demand, switch to verified direct connectivity, and release the relay allocation.

Limit all predictive probes to authorized peers and test networks. Enforce packet and byte budgets, rate limits, and stop conditions. Keep defensive findings in a separate research directory. Use published evidence and isolated mitigation checks to record prerequisites, implementation history, modern compatibility, and exposure. Production providers use supported network behavior.

## Development order

1. Audit the current protocol, device API, and CustHub implementation against this checklist. Consult RFCs, papers, open-source implementations, and observed router behavior. Record reuse opportunities and concrete gaps.
2. Run the three-node integration test. Keep traffic flowing between two nodes while adding a third, changing its allowed prefixes, and revoking it. Verify that each route change takes effect.
3. Deliver and validate standards-based and deployable providers first. Verify traffic during network changes and after the original seed goes offline. Run predictive experiments against this baseline and require measured gains before production use.

## Acceptance

Cover each of these conditions in a reproducible lab matrix. Repeat representative pairs on real residential, mobile, and enterprise networks.

- NAT mapping and filtering combinations
- Dual CGNAT and nested NAT
- Random and sequential port allocation
- Blocked UDP and IPv6-only networks
- Network roaming and NAT mapping expiry
- Packet loss, delay, and reordering

For each method, record success rate, setup latency at P50/P95/P99, probe count and bytes, CPU and memory use, connection maintenance cost, relay dependence, failure reasons, and security boundaries. Keep case-level results and use the applicable passing cases as regression tests.

Set a field target after measuring the attainable rate by network type. Record the observation window for each trial. A success requires bidirectional AXIS traffic on a direct path. Relay-only and failed sessions stay in the denominator. Publish sample counts and outcomes by network pair, and report native direct paths and overall connectivity separately.
