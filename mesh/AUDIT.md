# AXIS Mesh audit

## Per-item status

Native Mesh has **40 of 40 native implementation checks**
and **4 of 4 defensive reviews** complete. The [milestones](README.md#project-milestones)
are counted separately. The [Python results](https://github.com/Zichao-xu/AXIS-mesh/blob/2e8cfc9/AUDIT.md#historical-python-results) are retained for comparison.

The [v3 handoff](HANDOFF.md) records the runs on Linux arm64. LAN refers
to [three.py](lab/three.py) with [the packaged CLI](lab/mvp.py). WAN
refers to [wan.py](lab/wan.py) with the native executable. Measurements
include [field and controlled trials](research/README.md#native-measurements). The fleet-wide success target remains unverified.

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
| DERP-style relay | implemented | Full CLI with WAN `--derp` passed through a TLS DERP server with UDP blocked and the hub stopped. |
| Trusted member relay | implemented | WAN `--member` blocked A–B UDP and stopped the hub. Both ends received ciphertext via C, listening only on its signed tunnel address. |
| Reverse tunnel | implemented | WAN `--reverse` carried the bidirectional stream using outbound TCP only. |
| Temporary relay and automatic release | implemented | WAN `--turn` checked no allocation before demand, then confirmed two zero-lifetime refreshes at coturn after native direct recovery. |
