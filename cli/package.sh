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
      unzip -q "axis-tun-$os-$arch.zip" -d "$stage"
      mv "$stage/axis-tun-$os-$arch" "$dir"
      for file in wintun.dll LICENSE-Wintun.txt axis.sys axis.inf axis.cat install.ps1 uninstall.ps1 README.md; do
        test -s "$dir/$file"
      done
    else
      mkdir "$dir"
      install -m 755 "axis-tun-$os-$arch" "$dir/axis-tun"
    fi
    if [[ "$os" == darwin ]]; then
      mkdir -p "$dir/lib/axis-mesh"
      install -m 755 "mesh-darwin-$arch" "$dir/lib/axis-mesh/axis-mesh"
      cp "$src/../mesh/native/link.sh" "$src/../mesh/native/README.md" "$dir/lib/axis-mesh/"
      cp -R "$src/../mesh/native/notices" "$src/../mesh/native/NOTICE" "$dir/lib/axis-mesh/"
    fi
    if [[ "$os" == linux ]]; then
      mkdir "$dir/lib"
      mesh="$src/../mesh/native/build/pq/packages"
      tar -xzf "$mesh/axis-mesh-linux-$arch.tar.gz" -C "$dir/lib" \
        axis-mesh/axis-mesh axis-mesh/axis-tun axis-mesh/notices axis-mesh/README.md axis-mesh/source/NOTICE
      test "$dir/lib/axis-mesh/axis-tun" -ef "$dir/lib/axis-mesh/axis-mesh"
    fi
    (cd "$src" && CGO_ENABLED=0 GOOS=$os GOARCH=$arch go build -trimpath \
      -ldflags="-s -w -X main.version=$version" -o "$dir/axis$ext" .)
    test -s "$dir/axis$ext"
    test -s "$dir/axis-tun$ext"
    cp "$src/LICENSE-DERP" "$dir/"
    cp "$src/../third_party/mldsa-native/LICENSE" "$dir/LICENSE-mldsa-native"
    cp "$src/README.md" "$dir/TERMINAL.md"
    cp "$src/../platform/axis.conf.example" "$src/../LICENSE" "$dir/"
    (cd "$stage" && zip -qry "$name.zip" "$name")
    unzip -tq "$stage/$name.zip"
    mv "$stage/$name.zip" "$out/"
  done
done
