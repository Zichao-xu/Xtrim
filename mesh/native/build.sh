#!/bin/sh
set -eu
cd "$(dirname "$0")"
axis=$(cd ../../axis && pwd)
target=$1
out="build/pq/$target"
core="$axis/core"
mkdir -p "$out"
case "$target" in
    aarch64-linux-musl) set -- -mcpu=cortex_a53 "$core"/arch/aarch64/*linux64.S ;;
    x86_64-linux-musl) set -- "$core"/arch/x86_64/*elf.S ;;
    *) echo 'Expected aarch64-linux-musl or x86_64-linux-musl' >&2; exit 2 ;;
esac
compile() {
    zig cc -target "$target" -Os -Wall -Wextra -Wno-unused-parameter -ffunction-sections -fdata-sections \
        -I. -I"$axis/third_party/mldsa-native/mldsa" -I"$core/include" -I"$core/src" -I"$core/arch/aarch64" -I"$core/arch/x86_64" \
        -I"$axis/platform/kernel" -I"$axis/platform/linux/kmod" "$@"
}
# The engine is AXIS itself, unchanged: a separate program next to Mesh.
compile -O2 -s -static -pthread -Wl,--gc-sections -o "$out/axis-tun" \
    "$core/tools/axis-tun.c" "$core"/src/*.c "$core/src/pq_asm.S" "$@"
. ./deps.sh
compile -s -static -pthread -Wl,--gc-sections -o "$out/axis-mesh" \
    "$core"/src/*.c "$core/src/pq_asm.S" "$@"
ln -sf axis-mesh "$out/mesh"
