#!/bin/sh
# Reuse the CLI's pinned native dependencies and source list.
set -eu
cd "$(dirname "$0")/../../mesh/native"
out=$1
target=$2
mkdir -p "$out"
set --
. ./deps.sh
# NetworkExtension owns DNS on iOS.
version=${AXIS_VERSION:-$(git describe --tags --always --dirty)}
case "$version" in *[!a-zA-Z0-9._+-]*|'') exit 2;; esac
for arg do
    shift
    if [ "$arg" != exit_dns.c ]; then set -- "$@" "$arg"; fi
done
core=../../core
set -- "$@" -I. -I../../platform/ios -I../../third_party/mldsa-native/mldsa -I"$core/include" \
    -I"$core/src" -I"$core/tools" -I"$core/arch/aarch64" -I../../platform/kernel \
    "-DAXIS_BUILD=\"$version\"" -DAXIS_PACKET_FLOW -DAXIS_MESH_ENGINE -Os -ffunction-sections -fdata-sections ../../platform/ios/flow.c
case "$target" in
    linux)
        zig cc -target aarch64-linux-musl -static "$@" "$core"/arch/aarch64/*linux64.S \
            "$core"/src/*.c "$core/src/pq_asm.S" ../../platform/ios/tests/host.c -o "$out/flow-test" ;;
    *)
        cat ../../LICENSE "$core"/arch/licenses/BoringSSL "$core"/arch/licenses/OpenSSL \
            ../../third_party/mlkem-native/LICENSE ../../third_party/mldsa-native/LICENSE \
            >"$TARGET_BUILD_DIR/$UNLOCALIZED_RESOURCES_FOLDER_PATH/CoreLicenses.txt"
        xcrun clang -target "$target" -isysroot "$SDKROOT" -fapplication-extension \
            "$@" -r -nostdlib -o "$out/mesh.o" ;;
esac
