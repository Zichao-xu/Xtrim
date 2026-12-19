#!/bin/sh
# Build the same PacketFlow and Mesh as the iPhone extension. Only the
# operating system supplies the packet descriptor and routes.
set -eu
cd "$(dirname "$0")/.."
sh vendor/fetch-axis.sh
dest=$1
ndk=$2
api=$3
case "$(uname -s)" in
    Darwin) host=darwin-x86_64 ;;
    Linux) host=linux-x86_64 ;;
    *) echo 'Use a macOS or Linux Android SDK.' >&2; exit 1 ;;
esac
bin="$ndk/toolchains/llvm/prebuilt/$host/bin"
bridge=$PWD/native/android.c
version=$(cut -c1-12 vendor/axis/.revision)
cd vendor/axis/mesh/native
out="$PWD/build/android"
mkdir -p "$out" "$dest/assets"
set --
. ./deps.sh
# Android's VPN builder sets DNS.
for arg do
    shift
    if [ "$arg" != exit_dns.c ]; then set -- "$@" "$arg"; fi
done
core=../../core
cat ../../LICENSE "$core"/arch/licenses/BoringSSL "$core"/arch/licenses/OpenSSL \
    ../../third_party/mlkem-native/LICENSE ../../third_party/mldsa-native/LICENSE \
    >"$dest/assets/CoreLicenses.txt"

build() {
    abi=$1 arch=$2
    shift 2
    mkdir -p "$dest/jni/$abi"
    "$bin/$arch-linux-android$api-clang" -I. -I../../platform/ios -I../../third_party/mldsa-native/mldsa -I"$core/include" \
        -I"$core/src" -I"$core/tools" -I"$core/arch/$arch" -I../../platform/kernel \
        "-DAXIS_BUILD=\"$version\"" -DAXIS_PACKET_FLOW -DAXIS_MESH_ENGINE -Os -ffunction-sections -fdata-sections \
        -fPIC -fvisibility=hidden -shared -Wl,--gc-sections,-z,defs,-soname,libaxis.so -o "$dest/jni/$abi/libaxis.so" \
        "$@" "$bridge" ../../platform/ios/flow.c "$core"/src/*.c "$core/src/pq_asm.S"
}
build arm64-v8a aarch64 "$@" "$core"/arch/aarch64/*linux64.S
build x86_64 x86_64 "$@" "$core"/arch/x86_64/*elf.S
