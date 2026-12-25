#!/bin/sh
# Mesh, the AXIS core and the packet adapter for the iPhone extension, from the program's own sources.
set -eu
cd "$(dirname "$0")/../native"
sh ../../axis.sh
out=$1
target=$2
mkdir -p "$out"
set --
. ./deps.sh
# NetworkExtension owns DNS on iOS.
version=$(git -C ../../axis rev-parse --short=12 HEAD)
for arg do
    shift
    if [ "$arg" != exit_dns.c ]; then set -- "$@" "$arg"; fi
done
core=../../axis/core
set -- "$@" -I. -I../ios -I../../axis/third_party/mldsa-native/mldsa -I"$core/include" \
    -I"$core/src" -I"$core/tools" -I"$core/arch/aarch64" -I../../axis/platform/kernel \
    "-DAXIS_BUILD=\"$version\"" -DAXIS_PACKET_FLOW -Os -ffunction-sections -fdata-sections ../ios/flow.c \
    "$core"/src/*.c "$core/src/pq_asm.S"
case "$target" in
    linux)
        zig cc -target aarch64-linux-musl -static "$@" "$core"/arch/aarch64/*linux64.S \
            ../ios/tests/host.c -o "$out/flow-test" ;;
    *)
        cat ../LICENSE "$core"/arch/licenses/BoringSSL "$core"/arch/licenses/OpenSSL \
            ../../axis/third_party/mlkem-native/LICENSE ../../axis/third_party/mldsa-native/LICENSE \
            >"$TARGET_BUILD_DIR/$UNLOCALIZED_RESOURCES_FOLDER_PATH/CoreLicenses.txt"
        xcrun clang -target "$target" -isysroot "$SDKROOT" -fapplication-extension \
            "$@" "$core"/arch/aarch64/*ios64.S -r -nostdlib -o "$out/mesh.o" ;;
esac
