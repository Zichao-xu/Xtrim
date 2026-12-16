#!/usr/bin/env bash
# GitHub Ubuntu runner. Repackage the verified Linux release files without rebuilding them.
set -euo pipefail
tag=${1:?provide a version tag}
src=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'sudo rm -r "$work"' EXIT
mkdir "$work/input" "$work/bin"
for file in axis-linux-{amd64,arm64}.zip axis-mesh-linux-{amd64,arm64}.tar.gz; do
    cp "$file" "$work/input/"
    awk -v name="$file" '$2==name {print}' SHA256SUMS >>"$work/input/SHA256SUMS"
done
(cd "$work/input"; sha256sum -c SHA256SUMS)

# Use apk-tools 3 from a pinned Alpine filesystem, without changing the runner OS.
case $(uname -m) in
    x86_64) sha=56e2810205c17a5dff78cdd7b2c2af4ccdef16f18d765d5bb0f527438b136676 ;;
    aarch64) sha=3f1bd6811370264cc363bb991ff15ac67621b239ea6e25ff2eb22af3d0641473 ;;
    *) exit 2 ;;
esac
arch=$(uname -m)
curl --retry 3 -fsSL "https://dl-cdn.alpinelinux.org/alpine/v3.23/releases/$arch/alpine-minirootfs-3.23.8-$arch.tar.gz" -o "$work/alpine.tgz"
echo "$sha  $work/alpine.tgz" | sha256sum -c -
tar -xzf "$work/alpine.tgz" -C "$work" ./lib ./sbin/apk ./usr/lib
cat >"$work/bin/apk" <<SCRIPT
#!/bin/sh
exec "$work/lib/ld-musl-$arch.so.1" --library-path "$work/lib:$work/usr/lib" "$work/sbin/apk" "\$@"
SCRIPT
chmod +x "$work/bin/apk"
GOBIN="$work/bin" CGO_ENABLED=0 go install github.com/goreleaser/nfpm/v2/cmd/nfpm@v2.45.2
sudo apt-get update -qq
sudo apt-get install -y --no-install-recommends libarchive-tools
sudo env NFPM="$work/bin/nfpm" APK="$work/bin/apk" python3 "$src/build.py" "$work/input" --tag "$tag" --out "$work/out"
sudo env APK="$work/bin/apk" bash "$src/check.sh" "$work/input" "$work/out"

# GitHub assets share a flat namespace. Keep Alpine and OpenWrt APKs distinct.
mkdir native
cp "$work/out/"axis* native/
for f in "$work/out/openwrt/"*; do cp "$f" "native/openwrt-${f##*/}"; done
(cd native; test "$(find . -type f | wc -l)" -eq 12; sha256sum * > SHA256SUMS-linux)
