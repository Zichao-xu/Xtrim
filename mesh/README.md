# Xtrim

Xtrim decides who may join an AXIS network and finds paths between
members. It has one network format, managed format 7: `xtrim create`,
`xtrim invite` and `xtrim join` form a network on Linux (including OpenWrt),
macOS and Windows, and Xtrim on iPhone redeems the same ticket. The
[native C client](native/README.md) provides direct UDP, member relays,
signed exits and gateway subnets. Run `sh packages/linux.sh` at the Xtrim repository root for standalone static Linux
archives. Members hold ML-DSA-44 credentials and every pair of members
establishes its own key.

See the [managed Mesh guide](native/MANAGED.md) and the
[isolated lab](lab/README.md) for native checks. Python is used only for
development tests and offline analysis. The [audit](AUDIT.md) records the
implementation checklist, its evidence and the acceptance criteria.
[Mesh design](../docs/mesh.md) describes the target model.

## Target architecture

- Administrators sign membership, address assignments and member roles. Peers verify policy locally and exchange signed endpoint records. Consenting members help devices find each other. Established peers can connect without an always-on coordinator.
- Each candidate provider owns its state and shares observations through a common interface. Run promising providers concurrently within a probe budget. Select the best verified path using reachability, latency, loss, and stability.
- Authenticate peers and validate paths before use. Preserve AXIS encryption, replay protection, denial-of-service defenses, and session identity across path changes. Relays forward ciphertext.
- Mesh manages peers and paths. [AXIS Platform](https://github.com/Zichao-xu/AXIS/blob/main/platform/README.md) supplies system networking, and [AXIS App](../cli/README.md) provides the interface.

## References

STUN · [NAT behavior discovery](https://www.rfc-editor.org/rfc/rfc5780.html) · [ICE](https://www.rfc-editor.org/rfc/rfc8445.html) · [ICE TCP candidates](https://www.rfc-editor.org/rfc/rfc6544.html) · NAT-PMP · PCP · TURN · [CustHub](https://github.com/Zichao-xu/custhub)
