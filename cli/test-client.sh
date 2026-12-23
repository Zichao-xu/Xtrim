#!/usr/bin/env bash
# Exercise the same client layout in branch checks and release builds.
set -euo pipefail
client=$(cd "$1" && pwd)
cd "$(dirname "$0")/.."
if [[ -x "$client/lib/axis-mesh/axis-mesh" ]]; then
  usage=$("$client/axis" mesh)
  [[ "$usage" == *"exit MEMBER"* && "$usage" == *set-subnet* && "$usage" == *--via-member* && "$usage" == *--share-relay* && "$usage" != *--seed* ]]
fi
if [[ $(uname -s) == Linux ]]; then
  mesh="$client/lib/axis-mesh/axis-mesh"
  (cd mesh && python3 -m unittest discover -s tests)
  python3 mesh/native/interop.py "$mesh"
  sudo python3 core/tests/edit.py "$client/lib/axis-mesh/axis-tun"
  sudo python3 mesh/lab/three.py "$mesh" --managed
  sudo python3 mesh/lab/three.py "$mesh" --exit
  sudo bash app/traffic.sh "$client/axis"
else
  sudo /usr/bin/python3 app/smoke.py "$client/axis"
fi
python3 app/pairing_test.py "$client/axis"
sudo /usr/bin/python3 app/actions_test.py "$client/axis"
