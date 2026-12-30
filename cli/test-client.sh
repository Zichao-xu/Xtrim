#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Exercise the same client layout in branch checks and release builds.
set -euo pipefail
client=$(cd "$1" && pwd)
cd "$(dirname "$0")/.."
usage=$("$client/xtrim" mesh)
[[ "$usage" == *"xtrim mesh ["* && "$usage" == *"exit MEMBER"* && "$usage" == *set-subnet* && "$usage" == *--via-member* && "$usage" == *--share-relay* && "$usage" != *--seed* ]]
if [[ $(uname -s) == Linux ]]; then
  (cd mesh && python3 -m unittest discover -s tests)
  python3 mesh/native/interop.py "$client/xtrim"
  engine=$(mktemp)
  printf '#!/bin/sh\nexec "%s" axis "$@"\n' "$client/xtrim" >"$engine"
  chmod 755 "$engine"
  # The labs mostly wait for real time. Each gets its own network, network names and control sockets, so they run side by side.
  logs=$(mktemp -d) pids=()
  lab() {
    sudo unshare --mount --net sh -c 'for d in /run/netns /run/axis; do mkdir -p $d; mount -t tmpfs labs $d; done; ip link set lo up; exec "$@"' \
      sh "$@" >"$logs/${#pids[@]}" 2>&1 &
    pids+=($!)
  }
  lab python3 axis/core/tests/edit.py "$engine"
  lab python3 mesh/lab/three.py "$client/xtrim" --managed
  lab python3 mesh/lab/three.py "$client/xtrim" --private-routes
  lab python3 mesh/lab/three.py "$client/xtrim" --private-intro
  lab python3 mesh/lab/discovery.py "$client/xtrim" only-service routed-member silent-b silent-c late-service
  lab python3 mesh/lab/private_fallback.py "$client/xtrim" --stress 46
  lab python3 mesh/lab/private_fallback.py "$client/xtrim" --shuffle 46
  lab python3 mesh/lab/private_fallback.py "$client/xtrim" --tcp-roam
  lab python3 mesh/lab/private_fallback.py "$client/xtrim" --ice
  lab python3 mesh/lab/relay_legs.py "$client/xtrim" --two-relays
  lab python3 mesh/lab/relay_legs.py "$client/xtrim" --cold-tcp
  lab python3 mesh/lab/relay_legs.py "$client/xtrim" --warm-ice
  lab python3 mesh/lab/relay_legs.py "$client/xtrim" --gateway-down
  lab python3 mesh/lab/private_mapping.py "$client/xtrim"
  lab python3 mesh/lab/private_mapping.py "$client/xtrim" --no-stream
  lab python3 mesh/lab/private_mapping.py "$client/xtrim" --rotate --no-stream
  lab python3 mesh/lab/private_v6.py "$client/xtrim" --dual-delay
  lab python3 mesh/lab/private_v6.py "$client/xtrim" --no-default
  lab python3 mesh/lab/private_v6.py "$client/xtrim" --asymmetric
  lab python3 mesh/lab/multi_uplink.py "$client/xtrim"
  lab python3 mesh/lab/multi_uplink.py "$client/xtrim" --sole-aux
  lab python3 mesh/lab/multi_uplink.py "$client/xtrim" --two-addresses
  lab python3 mesh/lab/multi_uplink.py "$client/xtrim" --loss
  lab python3 mesh/lab/multi_uplink.py "$client/xtrim" --alias-loss
  lab python3 mesh/lab/multi_uplink.py "$client/xtrim" --exit-ice
  lab python3 mesh/lab/path_service.py "$client/xtrim" --mtu
  lab python3 mesh/lab/path_service.py "$client/xtrim" --recovery
  lab python3 mesh/lab/wan.py "$client/xtrim" --invite-private
  # Outlast the old 30-second DNS startup timeout, then restore the resolver.
  lab env LAB_EXIT_DNS_DELAY=35 python3 mesh/lab/three.py "$client/xtrim" --exit
  lab python3 mesh/lab/three.py "$client/xtrim" --restart
  lab python3 mesh/lab/wan.py "$client/xtrim" --introduce
  lab python3 mesh/lab/wan.py "$client/xtrim" --roam
  lab env LAB_READDRESS_MODE=live python3 mesh/lab/wan.py "$client/xtrim" --readdress
  lab bash cli/traffic.sh "$client/xtrim"
  failed=0
  for i in "${!pids[@]}"; do
    wait "${pids[$i]}" || failed=1
    cat "$logs/$i"
  done
  [[ $failed == 0 ]]
else
  sudo /usr/bin/python3 cli/smoke.py "$client/xtrim"
  # Installs the background service, so only on a disposable machine.
  if [[ -n ${GITHUB_ACTIONS:-} ]]; then
    numbered=$(mktemp -d)/xtrim # a development build has no version to compare
    sh cli/build.sh darwin "$(uname -m)" "$numbered" 2
    sudo DISPOSABLE_MAC=yes /usr/bin/python3 cli/control_test.py "$numbered" # sudo drops GITHUB_ACTIONS
  fi
fi
python3 cli/pairing_test.py "$client/xtrim"
sudo /usr/bin/python3 cli/actions_test.py "$client/xtrim"
