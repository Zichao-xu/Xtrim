#!/bin/sh
set -eu
cd "$(dirname "$0")"
# [ARCH OUTPUT VERSION]: another Mac processor, for releases
arch=${1:-$(uname -m)} target=${2:-../../build/xtrim} version=${3:-dev}
out=build/pq/darwin # generated headers
core=../../axis/core
mkdir -p "$out" ../../build
case "$arch" in
    arm64) set -- "$core"/arch/aarch64/*ios64.S ;;
    x86_64) set -- "$core"/arch/x86_64/*macosx.S ;;
    *) exit 2 ;;
esac
compile() {
    cc -arch "$arch" -mmacosx-version-min=14.0 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
        -I. -I../../axis/third_party/mldsa-native/mldsa -I"$core/include" -I"$core/src" \
        -I"$core/arch/aarch64" -I"$core/arch/x86_64" -I../../axis/platform/kernel -I../../axis/platform/linux/kmod "$@"
}
. ./program.sh
compile -Wl,-dead_strip -o "$target" -framework SystemConfiguration -framework CoreFoundation \
    "$core"/src/*.c "$core/src/pq_asm.S" "$@"
