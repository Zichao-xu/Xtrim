#!/bin/sh
# Run from a clean Mesh checkout with Zig.
set -eu
cd "$(dirname "$0")"
axis=$(cd ../axis && pwd)
out=${1:-native/build/pq/packages}
mkdir -p "$out"
grep -q '^#define AXIS_PROTOCOL_VERSION 247 ' "$axis/core/include/axis/dataplane.h" &&
grep -q '^#define AXIS_KIF_VERSION 247 ' "$axis/platform/kernel/axis_kif.h" || {
    echo 'Expected the AXIS E047 core (wire 247, KIF 247) in axis/: run axis.sh' >&2; exit 1;
}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
p="$tmp/xtrim-mesh"
mkdir -p "$p/notices"
cp LICENSE "$p/notices/AXIS"
for name in mlkem-native mldsa-native; do cp "$axis/third_party/$name/LICENSE" "$p/notices/$name"; done
ziglib=$(zig env | awk -F'"' '/lib_dir/{print $2;exit}')
cp "$ziglib/libc/musl/COPYRIGHT" "$p/notices/musl"
cp "$axis/core/arch/licenses/"* "$p/notices/"
export COPYFILE_DISABLE=1
mkdir "$p/source"
cp native/NOTICE "$p/source/"
# The full source includes Core, drivers and pinned dependency manifests.
rev=${GITHUB_SHA:-$(git rev-parse HEAD 2>/dev/null || echo main)}
printf '\nSource checkout (local edits may differ): https://github.com/Zichao-xu/Xtrim/tree/%s\n' "$rev" >>"$p/source/NOTICE"
cp native/notices/* "$p/notices/"
cp native/README.md native/MANAGED.md "$p/"
for pair in aarch64:arm64 x86_64:amd64; do
    target="${pair%:*}-linux-musl"
    cpu=${pair#*:}
    native/build.sh "$target"
    cp "native/build/pq/$target/xtrim-mesh" "$p/xtrim-mesh"
    cp "native/build/pq/$target/axis" "$p/axis"
    chmod 755 "$p/xtrim-mesh" "$p/axis"
    archive="$out/xtrim-mesh-linux-$cpu.tar.gz"
    tar -czf "$archive" -C "$tmp" xtrim-mesh
    if [ "$(wc -c < "$archive")" -gt 500000 ]; then
        echo "Mesh archive exceeds 500 kB on $cpu" >&2
        exit 1
    fi
done
(cd "$out" && shasum -a 256 xtrim-mesh-linux-arm64.tar.gz xtrim-mesh-linux-amd64.tar.gz >SHA256SUMS)
