# AXIS Mesh

AXIS Mesh decides who may join an AXIS network and finds paths between
members. The [native C client](native/README.md) provides LAN discovery,
direct UDP and relay over TCP on Linux, macOS and Windows, and on OpenWrt
through the [Linux packages](../packages/README.md). Run `make mesh` for
standalone static Linux archives. Members hold ML-DSA-44 credentials and
every pair of members has its own key. Use
[one connection command](native/README.md#connect-members) for trusted
LAN discovery, direct endpoints and optional member relays.

Use the [native setup guide](native/README.md#create-a-group) for installation
and [WAN setup](native/README.md#connect-across-networks). See the
[isolated lab](lab/README.md) for native checks. Python is used only for
development tests and offline analysis. The [audit](AUDIT.md) records the
implementation checklist, its evidence and the acceptance criteria.
[Mesh design](../docs/mesh.md) describes the target model.

## Target architecture

- Administrators sign membership and address assignments. Peers verify policy locally and exchange signed endpoint records. Known peers and self-hosted seeds help devices find each other. Established peers can connect without an always-on coordinator.
- Each candidate provider owns its state and shares observations through a common interface. Run promising providers concurrently within a probe budget. Select the best verified path using reachability, latency, loss, and stability.
- Authenticate peers and validate paths before use. Preserve AXIS encryption, replay protection, denial-of-service defenses, and session identity across path changes. Relays forward ciphertext.
- Mesh manages peers and paths. [AXIS Platform](../platform/README.md) supplies system networking, and [AXIS App](../app/README.md) provides the interface.

## References

STUN · [NAT behavior discovery](https://www.rfc-editor.org/rfc/rfc5780.html) · [ICE](https://www.rfc-editor.org/rfc/rfc8445.html) · [ICE TCP candidates](https://www.rfc-editor.org/rfc/rfc6544.html) · NAT-PMP · PCP · TURN · [CustHub](https://github.com/Zichao-xu/custhub)
