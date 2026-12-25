#!/bin/sh
# Fetch the Windows drivers AXIS published for the commit axis.sh pins, into the current directory.
# A release carries the newest AXIS: an older pin stops here.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
line=$(grep '^rev=' "$root/axis.sh")
rev=${line#rev=} rev=${rev%% *} tag=${line##* }
sums=08a6b8e210304b311f369cbdecc869ec345fc88bfee12d2fe35c97865ed63c2b # of the release's SHA256SUMS
get() { curl -fsSL --retry 3 -o "$1" "https://github.com/Zichao-xu/AXIS/releases/download/$tag/$1"; }
[ "$(git ls-remote https://github.com/Zichao-xu/AXIS "refs/tags/$tag" | cut -f1)" = "$rev" ] ||
    { echo "axis.sh pins $rev, but $tag is another commit" >&2; exit 1; }
latest=$(git ls-remote --tags --refs https://github.com/Zichao-xu/AXIS 'refs/tags/v*' | sed 's|.*/||' | sort -V | tail -1)
[ "$latest" = "$tag" ] || { echo "axis.sh pins $tag, but AXIS $latest is out" >&2; exit 1; }
get SHA256SUMS
echo "$sums  SHA256SUMS" | sha256sum -c -
for file in axis-windows-arm64.zip axis-windows-amd64.zip; do
    get "$file"
    grep "  $file\$" SHA256SUMS | sha256sum -c -
done
rm SHA256SUMS
