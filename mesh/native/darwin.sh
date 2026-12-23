#!/bin/sh
set -eu
cd "$(dirname "$0")"
out=build/pq/darwin # generated headers
core=../../axis/core
mkdir -p "$out" ../../build
case "$(uname -m)" in
    arm64) set -- "$core"/arch/aarch64/*ios64.S ;;
    x86_64) set -- "$core"/arch/x86_64/*macosx.S ;;
    *) exit 2 ;;
esac
compile() {
    cc -Os -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
        -I. -I../../axis/third_party/mldsa-native/mldsa -I"$core/include" -I"$core/src" \
        -I"$core/arch/aarch64" -I"$core/arch/x86_64" -I../../axis/platform/kernel -I../../axis/platform/linux/kmod "$@"
}
. ./deps.sh
compile -Wl,-dead_strip -o ../../build/xtrim-mesh -framework SystemConfiguration -framework CoreFoundation \
    "$core"/src/*.c "$core/src/pq_asm.S" "$@"
