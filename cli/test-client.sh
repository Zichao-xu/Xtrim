#!/usr/bin/env bash
# Exercise the same client layout in branch checks and release builds.
set -euo pipefail
client=$(cd "$1" && pwd)
cd "$(dirname "$0")/.."
if [[ -x "$client/xtrim-mesh" ]]; then
  usage=$("$client/xtrim" mesh)
  [[ "$usage" == *"xtrim mesh ["* && "$usage" == *"exit MEMBER"* && "$usage" == *set-subnet* && "$usage" == *--via-member* && "$usage" == *--share-relay* && "$usage" != *--seed* ]]
fi
if [[ $(uname -s) == Linux ]]; then
  mesh="$client/xtrim-mesh"
  (cd mesh && python3 -m unittest discover -s tests)
  python3 mesh/native/interop.py "$mesh"
  sudo python3 axis/core/tests/edit.py "$client/axis"
  sudo python3 mesh/lab/three.py "$mesh" --managed
  sudo python3 mesh/lab/three.py "$mesh" --exit
  sudo python3 mesh/lab/three.py "$mesh" --restart
  sudo bash cli/traffic.sh "$client/xtrim"
else
  sudo /usr/bin/python3 cli/smoke.py "$client/xtrim"
fi
python3 cli/pairing_test.py "$client/xtrim"
sudo /usr/bin/python3 cli/actions_test.py "$client/xtrim"
