# AXIS Mesh

See the [implementation checklist](../mesh/AUDIT.md#implementation-checklist) and [Linux guide](../mesh/native/README.md) for current support. This document describes the target design.

AXIS Mesh keeps peers connected for [AXIS](..). It decides who may connect and finds paths between them. Peers keep their identity and private address as networks change.

## Model

**A session owns a set of paths. Every connectivity technique is a source of candidate paths.**

- The AXIS core owns the session: authentication, replay protection, denial-of-service defenses, and moving traffic between paths without a new handshake. A path carries traffic only after the peer has authenticated on it.
- Mesh supplies candidates and chooses among validated paths by reachability, latency, loss, and stability. It never sees plaintext and never bypasses the core's checks.
- A relay is a path that forwards ciphertext. TURN, a consenting member and a reverse tunnel differ only in how the path is obtained.
- A new technique joins as a provider behind the common candidate interface, within a per-peer probe budget. It does not add a new kind of path or a new session state.

## Membership

One signed format (format 7, [D017](https://github.com/Zichao-xu/AXIS/blob/main/docs/kb/decisions/D017-one-way-to-form-a-network.md)). Administrators sign membership, address assignments and member roles: an exit, and a private subnet behind a member. Peers verify policy locally and exchange signed endpoint records. Consenting members help devices find each other. Established peers keep connecting without an always-on coordinator.

A role routes nothing by itself. A device opts in to an exit; members route a signed subnet unless it is local to them. While an exit carries a device's default routes, Mesh keeps its own outer sockets on the uplink, so a path never runs inside its own tunnel.

## Candidate sources

Each source needs its own evidence before it is checked off. Record inherited AXIS and CustHub capabilities separately from tested Mesh integration. Reuse working code where the interfaces and licenses allow it.

**Native.** Public IPv4 · native IPv6, including IPv6-only on both ends · LAN endpoint with internet disconnected · per-interface candidates, with traffic surviving loss of the active uplink.

**Port mapping.** UPnP IGD v1/v2 · NAT-PMP · PCP · lease renewal and release · withdrawal after a router reboot · rejection of an inner mapping behind a nested NAT, verified from outside.

**Observation.** STUN on the AXIS socket · several independent observers · mapping and filtering behavior, measured separately · hairpinning · CGNAT and nested NAT, suspected kept apart from confirmed · inbound and outbound UDP · idle mapping lifetime, which sets the keepalive interval.

**Coordinated traversal.** UDP hole punching between AXIS sockets · peer-reflexive candidates · IPv4/IPv6 racing so a stalled family does not block a usable path · TCP simultaneous open.

**Prediction.** Port allocation prediction · multiple candidate ports · birthday-paradox punching · CGNAT allocation patterns. Each is measured against the coordinated baseline under a fixed probe budget and enters production only with a measured gain.

**Relays.** Any relay path above, acquired on demand and released after a verified direct path replaces it.

## Path lifecycle

Measured against the session, not the provider: idle keepalive cost per hour · endpoint roaming · moving a live flow to another validated path · re-traversal after a path fails · Wi-Fi to cellular with the same inner flow resuming · relay-to-direct migration, with interruption and loss measured.

## Development order

1. Runtime peer changes in the core (after the userspace platform milestone in AXIS): add, update, and revoke peers while unaffected sessions keep passing traffic.
2. Path set in the core: several authenticated paths per session, switched without a handshake. Specify it, model it, test it.
3. Providers in order of reach per unit of complexity: native and LAN, STUN and UDP hole punching, one relay. Then port mapping. Prediction last, only against a measured baseline.

## Acceptance

Run each provider in a reproducible lab matrix: NAT mapping and filtering combinations, dual CGNAT, random and sequential port allocation, blocked UDP, IPv6-only, roaming, mapping expiry, loss, delay, and reordering. Repeat representative pairs on real residential, mobile, and enterprise networks. Record success rate, setup latency at P50/P95/P99, probes and bytes, CPU and memory, maintenance cost, relay dependence, and failure reasons. Keep case-level results as regression tests.

Target: every authorized pair connects, directly when the network allows it. Report direct connectivity and overall connectivity separately, with sample counts by network pair; relay-only and failed sessions stay in the denominator. Direct connectivity between two endpoint-dependent (symmetric) NATs depends on prediction, so its target is set from the prediction measurements, not in advance.

Probes run only between authorized peers and on test networks, with packet and byte budgets, rate limits, and stop conditions. Defensive research on NAT abuse (pwnat, ALG abuse, NAT Slipstreaming, conntrack helpers) is out of scope for AXIS.

## References

[STUN](https://www.rfc-editor.org/rfc/rfc8489.html) · [NAT behavior discovery](https://www.rfc-editor.org/rfc/rfc5780.html) · [ICE](https://www.rfc-editor.org/rfc/rfc8445.html) · [ICE TCP candidates](https://www.rfc-editor.org/rfc/rfc6544.html) · [NAT-PMP](https://www.rfc-editor.org/rfc/rfc6886.html) · [PCP](https://www.rfc-editor.org/rfc/rfc6887.html) · [TURN](https://www.rfc-editor.org/rfc/rfc8656.html) · [CustHub](https://github.com/Zichao-xu/custhub)
