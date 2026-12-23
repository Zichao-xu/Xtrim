#!/usr/bin/env bash
# Bundle the AXIS terminal client with the existing per-platform release assets.
# Run from the artifact directory after creating the Windows compatibility ZIPs.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
out=$PWD
version=${1:-dev}
[[ "$version" =~ ^[a-zA-Z0-9._+-]+$ ]] || { echo "Invalid AXIS version" >&2; exit 1; }
stage=$(mktemp -d)
trap 'rm -r "$stage"' EXIT

for os in darwin linux windows; do
  for arch in amd64 arm64; do
    name=axis-$os-$arch
    dir=$stage/$name
    ext=
    if [[ "$os" == windows ]]; then
      ext=.exe
      sh "$src/../mesh/native/windows.sh" "$arch"
      unzip -q "axis-tun-$os-$arch.zip" -d "$stage"
      mv "$stage/axis-tun-$os-$arch" "$dir"
      install -m 755 "$src/../mesh/native/build/pq/windows-$arch/axis-mesh.exe" "$dir/axis-mesh.exe"
      cp -R "$src/../mesh/native/notices" "$src/../mesh/native/NOTICE" "$dir/"
      for file in axis-mesh.exe wintun.dll LICENSE-Wintun.txt axis.sys axis.inf axis.cat install.ps1 uninstall.ps1 README.md; do
        test -s "$dir/$file"
      done
    else
      mkdir "$dir"
    fi
    if [[ "$os" == darwin ]]; then
      install -m 755 "axis-tun-$os-$arch" "$dir/axis-tun"
      mkdir -p "$dir/lib/axis-mesh"
      install -m 755 "mesh-darwin-$arch" "$dir/lib/axis-mesh/axis-mesh"
      cp "$src/../mesh/native/README.md" "$src/../mesh/native/MANAGED.md" "$dir/lib/axis-mesh/"
      cp -R "$src/../mesh/native/notices" "$src/../mesh/native/NOTICE" "$dir/lib/axis-mesh/"
    fi
    if [[ "$os" == linux ]]; then
      mkdir "$dir/lib"
      mesh="$src/../mesh/native/build/pq/packages"
      tar -xzf "$mesh/axis-mesh-linux-$arch.tar.gz" -C "$dir/lib" \
        axis-mesh/axis-mesh axis-mesh/axis-tun axis-mesh/notices axis-mesh/README.md axis-mesh/MANAGED.md axis-mesh/source/NOTICE
      mv "$dir/lib/axis-mesh/axis-tun" "$dir/axis-tun" # one engine, static, for both commands
    fi
    if [[ "$os" != windows ]]; then ln -s ../../axis-tun "$dir/lib/axis-mesh/axis-tun"; fi
    sh "$src/build.sh" "$dir/axis$ext" "$version" "$os" "$arch"
    test -s "$dir/axis$ext"
    test -s "$dir/axis-tun$ext"
    cp "$src/../axis/third_party/mldsa-native/LICENSE" "$dir/LICENSE-mldsa-native"
    if [ "$os" = windows ]; then cp "$src/../mesh/native/MANAGED.md" "$dir/MANAGED.md"; fi
    cp "$src/README.md" "$dir/TERMINAL.md"
    cp "$src/../axis/platform/axis.conf.example" "$src/../mesh/LICENSE" "$dir/"
    (cd "$stage" && zip -qry "$name.zip" "$name")
    unzip -tq "$stage/$name.zip"
    mv "$stage/$name.zip" "$out/"
  done
done
