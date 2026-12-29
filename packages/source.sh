#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Ship only committed product sources, the selected upstream revision and the
# three verified native archives. No working files, signing material or Git config.
set -eu
dest=$1
case "$dest" in /*) ;; *) dest="$PWD/$dest" ;; esac
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
rev=$(sed -n 's/^rev=\([0-9a-f]*\).*/\1/p' axis.sh)
test -n "$rev" && test "$(git -C axis rev-parse HEAD)" = "$rev"
p="$tmp/Xtrim"
mkdir -p "$p"
git archive HEAD | tar -xf - -C "$p"
test -s "$p/LICENSE" && test -s "$p/LICENSING.md"
mkdir -p "$p/axis" "$p/mesh/native/build"
git -C axis archive "$rev" | tar -xf - -C "$p/axis"
(cd "$p/axis" && git apply --no-index --check ../patches/axis-loss-link.patch)
for name in libjuice miniupnp phc-winner-argon2; do
    digest=$(awk -v n="$name" '$1=="fetch" && $2==n {print $4}' mesh/connect/deps.sh mesh/native/deps.sh)
    file="mesh/native/build/$name.tar.gz"
    echo "$digest  $file" | shasum -a 256 -c -
    cp "$file" "$p/$file"
done
printf 'Xtrim %s\nAXIS %s\n' "$(git rev-parse HEAD)" "$rev" >"$p/SOURCE-REVISION"
COPYFILE_DISABLE=1 tar -czf "$dest" -C "$tmp" Xtrim
