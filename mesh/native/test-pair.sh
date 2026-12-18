#!/bin/sh
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
ln -s "$(cd "$1" && pwd)/axis" "$d/axis"
client() { "$d/axis" mesh --home "$d/client" "$@"; }
router() { "$d/axis" mesh --home "$d/router" "$@"; }
client init 10.201.0.2 >"$d/c"
router init 10.201.0.1 >"$d/r"
echo fixture | client sign "$d/pair" "$d/c" "$d/r"
client enroll "$d/pair"
router enroll "$d/pair"
router peers | grep -Fx '10.201.0.2  peer'
client peers | grep -Fx '10.201.0.1  peer'
echo fixture | client sign "$d/conflict" "$d/c" "$d/r"
if router enroll "$d/conflict"; then exit 1; fi
printf x >>"$d/pair/members.pq"
if router enroll "$d/pair"; then exit 1; fi
