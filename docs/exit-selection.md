# Exit selection beyond a pair

Format 5 implements signed direct groups. The remaining design targets
include dynamic discovery and seamless transitions. Format 4 keeps its
two-member direct and 17-member discovery limits.

## Ownership

* Keep membership independent of subnet routing and default internet egress.
  A device can offer neither, either or both. Advertising an exit must not
  grant access. Intersect signed policy, authenticated offers and local
  selection before installing routes or DNS.
* Key choices by network and stable member ID. Never persist a row index,
  address, display name or endpoint as authority. Keep desired selection,
  effective exit and reachability separate. A removed or revoked member
  invalidates the selection even if a new device reuses its address.
* AXIS owns selection and publishes a versioned, machine-readable snapshot.
  Clients consume it without reading keys or parsing terminal output. Include
  display name, ID, tunnel addresses, offered capabilities, eligibility,
  observed state, freshness, selected ID and effective status. Separate a
  missing observation from evidence that a peer is offline.
* Resolve the selected ID against the current verified roster. Bind the
  DNS check to that tunnel. Check only the selected exit on the critical
  path. Commit default routes and DNS together, reject stale completions,
  and roll back both on failure. Keep more-specific member routes. Surface
  failure and require explicit consent to use another exit or go direct.

## Acceptance before expanding the preview

Use 100 devices including 50 advertising exits, duplicate names, offline
and revoked devices. Verify search, filtering, keyboard selection, a clear
no-exit option, preservation of membership and independent subnet routes.
Reorder the list, reuse an address and rotate a public endpoint. No action
may silently change identity. During A to B switches, test stale replies,
DNS failure, revocation, crash and reconnect. Verify actual egress and
resolver identity at both ends, including cached answers and IPv6 behavior.

Measure roster size, enrollment memory, verification work and idle traffic
before replacing the fixed signed format. Test mixed versions and explicit
migration. A larger client list alone does not establish scale.
