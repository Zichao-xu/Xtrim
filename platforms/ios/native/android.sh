#!/bin/sh
# Build the same PacketFlow and Mesh as the iPhone extension. Only the
# operating system supplies the packet descriptor and routes.
set -eu
cd "$(dirname "$0")/.."
sh ../../axis.sh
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
version=$(git -C ../../axis rev-parse --short=12 HEAD)
cd ../../mesh/native
out="$PWD/build/android"
mkdir -p "$out" "$dest/assets"
set --
. ./deps.sh
# Android's VPN builder sets DNS.
for arg do
    shift
    if [ "$arg" != exit_dns.c ]; then set -- "$@" "$arg"; fi
done
core=../../axis/core
cat ../LICENSE "$core"/arch/licenses/BoringSSL "$core"/arch/licenses/OpenSSL \
    ../../axis/third_party/mlkem-native/LICENSE ../../axis/third_party/mldsa-native/LICENSE \
    >"$dest/assets/CoreLicenses.txt"

build() {
    abi=$1 arch=$2
    shift 2
    mkdir -p "$dest/jni/$abi"
    "$bin/$arch-linux-android$api-clang" -I. -I../ios -I../../axis/third_party/mldsa-native/mldsa -I"$core/include" \
        -I"$core/src" -I"$core/tools" -I"$core/arch/$arch" -I../../axis/platform/kernel \
        "-DAXIS_BUILD=\"$version\"" -DAXIS_PACKET_FLOW -Os -ffunction-sections -fdata-sections \
        -fPIC -fvisibility=hidden -shared -Wl,--gc-sections,-z,defs,-soname,libaxis.so -o "$dest/jni/$abi/libaxis.so" \
        "$@" "$bridge" ../ios/flow.c "$core"/src/*.c "$core/src/pq_asm.S"
}
build arm64-v8a aarch64 "$@" "$core"/arch/aarch64/*linux64.S
build x86_64 x86_64 "$@" "$core"/arch/x86_64/*elf.S
