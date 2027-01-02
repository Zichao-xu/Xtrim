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
native=$PWD/native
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
    # Two libraries, each with its own copy of the engine: mesh/ios/README.md.
    for part in axis:android invite:invite; do
        lib=lib${part%:*}.so
        packet_flow "$bin/$arch-linux-android$api-clang" -I"$core/arch/$arch" \
            -fPIC -fvisibility=hidden -shared -Wl,--gc-sections,-z,defs,-soname,"$lib" -o "$dest/jni/$abi/$lib" \
            "$@" "$native/${part#*:}.c" &
        eval "${part%:*}=\$!"
    done
    wait "$axis"
    wait "$invite"
}
build arm64-v8a aarch64 "$@" "$core"/arch/aarch64/*linux64.S
build x86_64 x86_64 "$@" "$core"/arch/x86_64/*elf.S
