# AXIS Mesh

The [native C client](native/README.md) shares LAN discovery, direct UDP
and AXIS E047 relay over TCP across Linux, macOS and Windows.
Run `make mesh` for standalone static Linux archives, including OpenWrt.
This experimental profile uses ML-DSA-44 credentials and mandatory pair
keys. Existing signed format 4 and 5 networks keep their identities.
Use [one connection command](native/README.md#connect-members) for
trusted LAN discovery, direct endpoints and optional member relays.
Pre-PQ groups require fresh enrollment.

Use the [native setup guide](native/README.md#create-a-group) for installation
and [WAN setup](native/README.md#connect-across-networks). See the
[isolated lab](lab/README.md) for native checks. Python is used only for
development tests and offline analysis.

## Target architecture

- Administrators sign membership and address assignments. Peers verify policy locally and exchange signed endpoint records. Known peers and self-hosted seeds help devices find each other. Established peers can connect without an always-on coordinator.
- Each candidate provider owns its state and shares observations through a common interface. Run promising providers concurrently within a probe budget. Select the best verified path using reachability, latency, loss, and stability.
- Authenticate peers and validate paths before use. Preserve AXIS encryption, replay protection, denial-of-service defenses, and session identity across path changes. Relays forward ciphertext.
- Mesh manages peers and paths. [AXIS Platform](../platform/README.md) supplies system networking, and [AXIS App](../app/README.md) provides the interface.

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

The [per-item audit](AUDIT.md#per-item-status) records the evidence and remaining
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

## References

STUN · [NAT behavior discovery](https://www.rfc-editor.org/rfc/rfc5780.html) · [ICE](https://www.rfc-editor.org/rfc/rfc8445.html) · [ICE TCP candidates](https://www.rfc-editor.org/rfc/rfc6544.html) · NAT-PMP · PCP · TURN · [CustHub](https://github.com/Zichao-xu/custhub)
