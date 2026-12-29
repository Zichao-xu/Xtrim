#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Run beside client-darwin-* and the drivers/ directory from this build.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
out=$PWD
version=${1:-dev}
[[ "$version" =~ ^[a-zA-Z0-9._+-]+$ ]] || { echo "Invalid Xtrim version" >&2; exit 1; }
stage=$(mktemp -d)
trap 'rm -r "$stage"' EXIT

for os in darwin linux windows; do
  for arch in amd64 arm64; do
    name=xtrim-$os-$arch
    dir=$stage/$name
    mkdir "$dir"
    ext=
    if [[ "$os" == windows ]]; then
      ext=.exe
      sh "$src/build.sh" windows "$arch" "$dir/xtrim.exe" "$version"
      sdk="$src/../axis/core/build/sdk/wintun"
      cp "$sdk/bin/$arch/wintun.dll" "drivers/$arch"/axis.{sys,inf,cat} "$dir/"
      cp "$sdk/LICENSE.txt" "$dir/LICENSE-Wintun.txt"
      cp "$src/../axis/platform/windows/kmod/"{install,uninstall}.ps1 "$dir/"
      cp "$src/../mesh/native/README.md" "$dir/README.md"
      for file in wintun.dll LICENSE-Wintun.txt axis.sys axis.inf axis.cat install.ps1 uninstall.ps1 README.md; do
        test -s "$dir/$file"
      done
    fi
    if [[ "$os" == darwin ]]; then
      install -m 755 "client-darwin-$arch" "$dir/xtrim"
      cp "$src/../mesh/native/README.md" "$src/../mesh/native/MANAGED.md" "$dir/"
    fi
    if [[ "$os" == linux ]]; then
      linux="$src/../build/packages"
      tar -xzf "$linux/xtrim-linux-$arch.tar.gz" -C "$dir" --strip-components=1
    fi
    test -s "$dir/xtrim$ext"
    sh "$src/../packages/notices.sh" "$dir"
    if [ "$os" = windows ]; then cp "$src/../mesh/native/MANAGED.md" "$dir/MANAGED.md"; fi
    cp "$src/README.md" "$dir/TERMINAL.md"
    cp "$src/../axis/platform/axis.conf.example" "$dir/"
    (cd "$stage" && zip -qry "$name.zip" "$name")
    unzip -tq "$stage/$name.zip"
    mv "$stage/$name.zip" "$out/"
  done
done
