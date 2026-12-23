#!/bin/sh
# Fetch the engine and drivers AXIS published for the commit axis.sh pins, into the current directory.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
line=$(grep '^rev=' "$root/axis.sh")
rev=${line#rev=} rev=${rev%% *} tag=${line##* }
sums=6e84db12ff7f3a7e7eb333e6fb8321345c32920806a74d340bceaf7761ea380c # of the release's SHA256SUMS
get() { curl -fsSL --retry 3 -o "$1" "https://github.com/Zichao-xu/AXIS/releases/download/$tag/$1"; }
[ "$(git ls-remote https://github.com/Zichao-xu/AXIS "refs/tags/$tag" | cut -f1)" = "$rev" ] ||
    { echo "axis.sh pins $rev, but $tag is another commit" >&2; exit 1; }
get SHA256SUMS
echo "$sums  SHA256SUMS" | sha256sum -c -
for file in axis-darwin-arm64 axis-darwin-amd64 axis-linux-arm64 axis-linux-amd64 axis-windows-arm64.zip axis-windows-amd64.zip; do
    get "$file"
    grep "  $file\$" SHA256SUMS | sha256sum -c -
done
rm SHA256SUMS
