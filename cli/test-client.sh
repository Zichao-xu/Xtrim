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
  sudo python3 axis/core/tests/edit.py "$engine"
  sudo python3 mesh/lab/three.py "$client/xtrim" --managed
  sudo python3 mesh/lab/three.py "$client/xtrim" --exit
  sudo python3 mesh/lab/three.py "$client/xtrim" --restart
  sudo bash cli/traffic.sh "$client/xtrim"
else
  sudo /usr/bin/python3 cli/smoke.py "$client/xtrim"
  # Installs the background service, so only on a disposable machine.
  if [[ -n ${GITHUB_ACTIONS:-} ]]; then
    numbered=$(mktemp -d)/xtrim # a development build has no version to compare
    sh mesh/native/darwin.sh "$(uname -m)" "$numbered" 2
    sudo DISPOSABLE_MAC=yes /usr/bin/python3 cli/control_test.py "$numbered" # sudo drops GITHUB_ACTIONS
  fi
fi
python3 cli/pairing_test.py "$client/xtrim"
sudo /usr/bin/python3 cli/actions_test.py "$client/xtrim"
