# AXIS Mesh audit

## Per-item status

Native Mesh has **39 of 39 native implementation checks**
and **4 of 4 defensive reviews** complete. The [milestones](#project-milestones)
are counted separately. The [Python results](https://github.com/Zichao-xu/AXIS-mesh/blob/2e8cfc9/AUDIT.md#historical-python-results) are retained for comparison.

This evidence predates the single format ([D017](../docs/kb/decisions/D017-one-way-to-form-a-network.md)).
The rows that cite a WAN mode (`--v6`, `--multi`, `--pcp` and the rest) and the LAN
rows were measured with the dedicated hub, seeds and LAN beacons, which are
removed; their lab modes are in git history at commit 2843a71 (`mesh/lab/wan.py`,
`mesh/lab/mvp.py`). The path mechanisms remain in format 7, but those rows
are not re-verified on it. Format 7 lab coverage today: [three.py](lab/three.py)
`--managed`, `--managed-v6`, `--managed-offline`, `--exit` and [wan.py](lab/wan.py)
`--invite-nat`, `--invite-remap`, `--invite-hints`. Measurements include
[field and controlled trials](research/README.md#native-measurements). The fleet-wide success target remains unverified.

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
| STUN | implemented | [STUN](native/stun.c) and [direct traffic](native/node.c) share the IPv4 UDP socket. WAN `--dual` checked the report. |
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
| Path quality measurement | implemented | [Path selection](native/node.c) tracks smoothed RTT, probe loss and consecutive misses. The dual-stack test replaced delayed and blocked paths. |
| Relay-to-direct migration | implemented | The default WAN run measured a 30.51 ms maximum transition gap and 12 of 12 ping replies. |
| TURN | implemented | WAN `--turn` used authenticated UDP allocations at both ends. Direct host-to-relay traffic was blocked. |
| Trusted member relay | implemented | WAN `--member` blocked A–B UDP and stopped the hub. Both ends received ciphertext via C, listening only on its signed tunnel address. |
| Reverse tunnel | implemented | WAN `--reverse` carried the bidirectional stream using outbound TCP only. |
| Temporary relay and automatic release | implemented | WAN `--turn` checked no allocation before demand, then confirmed two zero-lifetime refreshes at coturn after native direct recovery. |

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
work. The [Linux arm64 VM runs](../docs/HANDOFF.md) cover live signed edits
with both data paths and 22 WAN cases. The [field checks](research/README.md#native-measurements) cover
public IPv4, STUN, two carrier access networks and Wi-Fi to cellular handoff. Section E counts completed
measurements. Its experiments are excluded from release binaries.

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
