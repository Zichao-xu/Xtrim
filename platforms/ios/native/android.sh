#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only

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
cd ../../mesh/native
out="$PWD/build/android"
mkdir -p "$out" "$dest/assets"
set --
. ../ios/packet-flow.sh
licenses >"$dest/assets/CoreLicenses.txt"

build() {
    abi=$1 arch=$2
    shift 2
    mkdir -p "$dest/jni/$abi"
    packet_flow "$bin/$arch-linux-android$api-clang" -I"$core/arch/$arch" \
        -fPIC -fvisibility=hidden -shared -Wl,--gc-sections,-z,defs,-soname,libaxis.so -o "$dest/jni/$abi/libaxis.so" \
        "$@" "$bridge"
}
build arm64-v8a aarch64 "$@" "$core"/arch/aarch64/*linux64.S
build x86_64 x86_64 "$@" "$core"/arch/x86_64/*elf.S
