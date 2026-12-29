#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Package the Linux client for both supported architectures.
set -eu
cd "$(dirname "$0")/../mesh"
axis=$(cd ../axis && pwd)
out=../build/packages
version=${1:-dev}
mkdir -p "$out"
grep -q '^#define AXIS_PROTOCOL_VERSION 247 ' "$axis/core/include/axis/dataplane.h" &&
grep -q '^#define AXIS_KIF_VERSION 247 ' "$axis/platform/kernel/axis_kif.h" || {
    echo 'Expected the AXIS E047 core (wire 247, KIF 247) in axis/: run axis.sh' >&2; exit 1;
}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
p="$tmp/xtrim"
sh ../packages/notices.sh "$p"
ziglib=$(zig env | awk -F'"' '/lib_dir/{print $2;exit}')
cp "$ziglib/libc/musl/COPYRIGHT" "$p/notices/musl"
export COPYFILE_DISABLE=1
mkdir "$p/source"
cp native/NOTICE "$p/source/"
# The full source includes Core, drivers and pinned dependency manifests.
rev=${GITHUB_SHA:-$(git rev-parse HEAD 2>/dev/null || echo main)}
printf '\nSource checkout (local edits may differ): https://github.com/Zichao-xu/Xtrim/tree/%s\n' "$rev" >>"$p/source/NOTICE"
cp native/README.md native/MANAGED.md "$p/"
for pair in aarch64:arm64 x86_64:amd64; do
    cpu=${pair#*:}
    sh ../cli/build.sh linux "${pair%:*}" "$p/xtrim" "$version"
    chmod 755 "$p/xtrim"
    archive="$out/xtrim-linux-$cpu.tar.gz"
    tar -czf "$archive" -C "$tmp" xtrim
    if [ "$(wc -c < "$archive")" -gt 500000 ]; then
        echo "Xtrim archive exceeds 500 kB on $cpu" >&2
        exit 1
    fi
done
(cd "$out" && shasum -a 256 xtrim-linux-arm64.tar.gz xtrim-linux-amd64.tar.gz >SHA256SUMS)
