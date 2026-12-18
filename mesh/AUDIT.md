# AXIS Mesh audit

## Per-item status

Native Mesh has **18 of 40 implementation checks**
and **4 of 4 defensive reviews** complete. The [milestones](README.md#project-milestones)
are counted separately. The [Python results](https://github.com/Zichao-xu/AXIS-mesh/blob/2e8cfc9/AUDIT.md#historical-python-results) are retained for comparison.

The [v3 handoff](HANDOFF.md) records the runs on Linux arm64. LAN refers
to [three.py](lab/three.py) with [the packaged CLI](lab/mvp.py). WAN
refers to [wan.py](lab/wan.py) with the native executable. Measurements
describe individual isolated runs. The field target remains unverified.

| Item | Mesh status | Native evidence or remaining check |
|---|---|---|
| Public IPv4 | unverified | Requires two public IPv4 hosts. The lab used isolated networks. |
| IPv6 | implemented | WAN `--v6` carried the stream on IPv6 alone. The lab checked IPv6 packet counters. |
| Local network | implemented | The LAN lab verified bidirectional traffic on all three pairs, restart and address change. |
| Multiple interfaces, addresses, and uplinks | partial | Dual-stack selection works. Independent uplink enumeration and interface failover remain open. |
| UPnP IGD v1/v2 | missing | No native IGD provider for either version. |
| NAT-PMP | missing | No native NAT-PMP client. |
| PCP | missing | No native PCP client. |
| Mapping lease management | missing | Gateway lease renewal and removal need a mapping provider. |
| Mapping failure and recovery | missing | Gateway mapping withdrawal and recovery remain untested. |
| Mapping verification through nested NAT | missing | No native gateway mapping to verify beyond the outer NAT. |
| STUN | implemented | [STUN](native/stun.c) and [direct traffic](native/node.c) share the IPv4 UDP socket. WAN `--dual` checked the report. |
| Multiple observers | implemented | WAN `--dual` used two isolated observer networks. Three replies differed and one was missing. |
| NAT mapping behavior | implemented | WAN `--dual` varied destination IP and port separately and verified both changes. |
| NAT filtering behavior | implemented | WAN `--diagnostics` held the mapping fixed and tested the original source, a different port and a different IP. Both clients detected the two independent changes. |
| Hairpinning | implemented | WAN `--hairpin` verified the shared external address, both translated forwarding directions and a live TCP flow after hub shutdown. |
| CGNAT and nested NAT | unverified | The dual NAT lab does not establish carrier NAT or identify nested layers. |
| UDP reachability | implemented | WAN `--diagnostics` distinguished unseen outbound packets, blocked return and confirmed round trips. The same TCP flow then used authenticated direct UDP. |
| NAT mapping lifetime | missing | No idle lifetime measurement or keepalive adaptation. |
| UDP hole punching | implemented | Default WAN run switched from blocked UDP to direct traffic between two NATs. |
| TCP simultaneous open | missing | Outbound hub TCP does not exercise simultaneous open. |
| ICE candidate gathering and connectivity checks | missing | No native ICE provider. |
| Peer-reflexive candidate discovery | implemented | WAN `--reflexive` verified the new source port. Only that port carried AXIS data. |
| IPv4 and IPv6 racing | implemented | WAN `--dual` used IPv4 while IPv6 stalled, then switched to IPv6 and back. |
| NAT port allocation prediction | partial | [Offline replay](research/README.md) only. No measured increase in direct sessions. |
| Multiple candidate ports | partial | Synthetic matches only. Live gains and packet costs remain unknown. |
| Birthday-paradox hole punching | partial | Synthetic collisions only. No end-to-end comparison. |
| CGNAT port allocation research | unverified | No representative carrier observations. |
| ICMP and pwnat | reviewed | [Defensive review](research/README.md#icmp-and-pwnat) covers assumptions, filtering and exposure. |
| ALG abuse | reviewed | [Defensive review](research/README.md#protocol-helpers) covers helper assignment and mitigations. |
| NAT Slipstreaming | reviewed | [Defensive review](research/README.md#nat-slipstreaming) covers advisory scope and mitigation checks. |
| Netfilter connection tracking and expectations | reviewed | [Defensive review](research/README.md#netfilter-expectations) records helper policy and isolated checks. |
| NAT keepalive | partial | Keepalives exist. Idle survival and hourly byte and packet costs remain unmeasured. |
| Endpoint roaming | implemented | WAN `--roam` authenticated the new gateway address while TCP stayed active. |
| Connection migration | implemented | WAN `--dual` checked the live stream and both handshake timestamps on family changes. |
| Dynamic re-punching | implemented | The default WAN run blocked direct UDP, verified relay fallback and restored direct traffic. |
| Session recovery after a network change | partial | Gateway roaming passed. A Wi-Fi to cellular transition still needs field evidence. |
| Multipath racing | implemented | WAN `--dual` measured the switch to IPv6 within 3.67 s under IPv4 delay. |
| Path quality measurement | implemented | [Path selection](native/node.c) tracks smoothed RTT, probe loss and consecutive misses. The dual-stack test replaced delayed and blocked paths. |
| Relay-to-direct migration | implemented | The default WAN run measured a 30.51 ms maximum transition gap and 12 of 12 ping replies. |
| TURN | missing | No native TURN allocation or transport. |
| DERP-style relay | missing | The dedicated AXIS hub does not implement DERP. |
| Trusted member relay | missing | No consenting member relay after seed loss. |
| Reverse tunnel | implemented | WAN `--reverse` carried the bidirectional stream using outbound TCP only. |
| Temporary relay and automatic release | partial | Traffic returns to direct UDP. The hub connection stays up and allocation release is unverified. |
