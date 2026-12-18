#!/bin/sh
set -eu
cd "$(dirname "$0")"
axis=$(cd ../.. && pwd)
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
compile -DAXIS_MESH_ENGINE -Dmain=axis_tun_main -c "$core/tools/axis-tun.c" -o "$out/tun.o"
. ./deps.sh
compile -DAXIS_MESH_ENGINE -s -static -pthread -Wl,--gc-sections -o "$out/axis-mesh" \
    main.c keys.c lan.c hubkey.c transport.c hub.c node.c stun.c mapping.c candidates.c ice_path.c derp.c \
    "$out/tun.o" "$core"/src/*.c "$core/src/pq_asm.S" "$@"
ln -sf axis-mesh "$out/axis-tun"
ln -sf axis-mesh "$out/mesh"
