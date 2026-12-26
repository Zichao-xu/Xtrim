#!/usr/bin/env bash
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
      sh "$src/../mesh/native/windows.sh" "$arch" "$version"
      sdk="$src/../axis/core/build/sdk/wintun"
      cp "$sdk/bin/$arch/wintun.dll" "drivers/$arch"/axis.{sys,inf,cat} "$dir/"
      cp "$sdk/LICENSE.txt" "$dir/LICENSE-Wintun.txt"
      cp "$src/../axis/platform/windows/kmod/"{install,uninstall}.ps1 "$dir/"
      cp "$src/../mesh/native/README.md" "$dir/README.md"
      install -m 755 "$src/../mesh/native/build/pq/windows-$arch/xtrim.exe" "$dir/xtrim.exe"
      cp -R "$src/../mesh/native/notices" "$src/../mesh/native/NOTICE" "$dir/"
      for file in wintun.dll LICENSE-Wintun.txt axis.sys axis.inf axis.cat install.ps1 uninstall.ps1 README.md; do
        test -s "$dir/$file"
      done
    fi
    if [[ "$os" == darwin ]]; then
      install -m 755 "client-darwin-$arch" "$dir/xtrim"
      cp "$src/../mesh/native/README.md" "$src/../mesh/native/MANAGED.md" "$dir/"
      cp -R "$src/../mesh/native/notices" "$src/../mesh/native/NOTICE" "$dir/"
    fi
    if [[ "$os" == linux ]]; then
      mesh="$src/../mesh/native/build/pq/packages"
      tar -xzf "$mesh/xtrim-linux-$arch.tar.gz" -C "$dir" --strip-components=1
    fi
    test -s "$dir/xtrim$ext"
    cp "$src/../axis/third_party/mldsa-native/LICENSE" "$dir/LICENSE-mldsa-native"
    if [ "$os" = windows ]; then cp "$src/../mesh/native/MANAGED.md" "$dir/MANAGED.md"; fi
    cp "$src/README.md" "$dir/TERMINAL.md"
    cp "$src/../axis/platform/axis.conf.example" "$src/../mesh/LICENSE" "$dir/"
    (cd "$stage" && zip -qry "$name.zip" "$name")
    unzip -tq "$stage/$name.zip"
    mv "$stage/$name.zip" "$out/"
  done
done
