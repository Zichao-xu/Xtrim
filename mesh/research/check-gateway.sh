#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Disposable namespace only. Read back the fixture policy and expectation count.
set -eu
exec unshare -n sh -eu <<'SH'
nft -f - <<'NFT'
table inet fixture {
  chain input {
    type filter hook input priority filter; policy drop;
    ct state established,related accept
    meta l4proto {icmp, ipv6-icmp} accept
  }
  chain forward {
    type filter hook forward priority filter; policy drop;
    ct state established accept
  }
}
NFT
printf 'Kernel %s\n' "$(uname -r)"
rules=$(nft list ruleset)
test "$(printf '%s\n' "$rules"|grep -c 'policy drop')" -eq 2
if printf '%s\n' "$rules"|grep -Eq 'ct helper|ct expectation'; then exit 1; fi
echo "Input and forward default drop. No explicit helpers or expectations."
auto=/proc/sys/net/netfilter/nf_conntrack_helper
if test -e "$auto"; then
    test "$(cat "$auto")" = 0
    echo "Automatic assignment disabled."
else
    echo "Legacy automatic assignment switch absent."
fi
expectations=$(conntrack -L expect)
test -z "$expectations"
echo "No active expectations."
SH
