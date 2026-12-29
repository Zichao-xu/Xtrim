#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# GitHub Ubuntu runner. Repackage the verified Linux release files without rebuilding them.
set -euo pipefail
bash "$(dirname "$0")/test-exit-dns.sh"
version=${1:?provide a version}
src=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'sudo rm -r "$work"' EXIT
mkdir "$work/input" "$work/bin"
for file in xtrim-linux-{amd64,arm64}.zip; do
    cp "$file" "$work/input/"
    awk -v name="$file" '$2==name {print}' SHA256SUMS >>"$work/input/SHA256SUMS"
done
(cd "$work/input"; sha256sum -c SHA256SUMS)

source "$src/apk-tool.sh"
case "$arch" in
    x86_64) nfpm_sha=1b951e9c0a133a90968e85999b1590046673896b5b41d0d1ea926d7cfff32102 ;;
    aarch64) nfpm_sha=6aa0cbebe06d37e992b5412576d4f5658e199b923df6020fae0f68aad9c2abb7 ;;
esac
# Reuse the upstream tool instead of compiling its Go dependency tree on every run.
curl --retry 3 -fsSL "https://github.com/goreleaser/nfpm/releases/download/v2.45.2/nfpm_2.45.2_Linux_${arch/aarch64/arm64}.tar.gz" -o "$work/nfpm.tgz"
echo "$nfpm_sha  $work/nfpm.tgz" | sha256sum -c -
tar -xzf "$work/nfpm.tgz" -C "$work/bin" nfpm
sudo apt-get update -qq
sudo apt-get install -y --no-install-recommends libarchive-tools rpm pacman-package-manager
sudo env NFPM="$work/bin/nfpm" APK="$work/bin/apk" python3 "$src/build.py" "$work/input" --tag "$version" --out "$work/out"
sudo env APK="$work/bin/apk" bash "$src/check.sh" "$work/input" "$work/out"
# An upgrade must replace the running program. The OpenWrt packages need a rootfs: see upgrade-lab.sh.
for f in "$work/out/"xtrim*{"$(dpkg --print-architecture)".deb,"$arch".rpm,"$arch".pkg.tar.zst}; do
    sudo bash "$src/upgrade-lab.sh" "$f" "$f"
done

# GitHub assets share a flat namespace. Keep Alpine and OpenWrt APKs distinct.
mkdir native
cp "$work/out/"xtrim* native/
for f in "$work/out/openwrt/"*; do cp "$f" "native/openwrt-${f##*/}"; done
(cd native; sha256sum * > SHA256SUMS-linux)
# Reject any package without a matching repository before creating a release.
PYTHONPATH="$src" python3 -c 'import sys, feeds; feeds.inputs(feeds.Path("native"), sys.argv[1])' "$version"
