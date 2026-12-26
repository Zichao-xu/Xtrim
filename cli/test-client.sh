#!/usr/bin/env bash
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
  lab python3 mesh/lab/three.py "$client/xtrim" --exit
  lab python3 mesh/lab/three.py "$client/xtrim" --restart
  lab bash cli/traffic.sh "$client/xtrim"
  failed=0
  for i in "${!pids[@]}"; do
    wait "${pids[$i]}" || failed=1
    cat "$logs/$i"
  done
  [[ $failed == 0 ]]
else
  sudo /usr/bin/python3 cli/smoke.py "$client/xtrim"
fi
python3 cli/pairing_test.py "$client/xtrim"
sudo /usr/bin/python3 cli/actions_test.py "$client/xtrim"
