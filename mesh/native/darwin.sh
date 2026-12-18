#!/bin/sh
set -eu
cd "$(dirname "$0")"
out=../../core/build/lib/axis-mesh
core=../../core
mkdir -p "$out"
case "$(uname -m)" in
    arm64) set -- "$core"/arch/aarch64/*ios64.S ;;
    x86_64) set -- "$core"/arch/x86_64/*macosx.S ;;
    *) exit 2 ;;
esac
compile() {
    cc -Os -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -DAXIS_MESH_ENGINE \
        -I. -I../../third_party/mldsa-native/mldsa -I"$core/include" -I"$core/src" \
        -I"$core/arch/aarch64" -I"$core/arch/x86_64" -I../../platform/kernel -I../../platform/linux/kmod "$@"
}
compile -Dmain=axis_tun_main -c "$core/tools/axis-tun.c" -o "$out/tun.o"
. ./deps.sh
compile -Wl,-dead_strip -o "$out/axis-mesh" main.c keys.c lan.c hubkey.c transport.c hub.c node.c stun.c mapping.c candidates.c ice_path.c derp.c exit_dns.c -framework SystemConfiguration -framework CoreFoundation \
    "$out/tun.o" "$core"/src/*.c "$core/src/pq_asm.S" "$@"
cp link.sh "$out/"
