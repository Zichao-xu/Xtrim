#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Mesh, the AXIS core and the packet adapter for the iPhone extension, from the program's own sources.
set -eu
cd "$(dirname "$0")/../native"
sh ../../axis.sh
out=$1
target=$2
mkdir -p "$out"
set -- -I../../axis/core/arch/aarch64
. ../ios/packet-flow.sh
# The Apple and Linux harness link architecture assembly last.
compile() {
    case "$target" in
        linux)
            zig cc -target aarch64-linux-musl -static "$@" "$core"/arch/aarch64/*linux64.S \
                ../ios/tests/host.c -o "$out/flow-test" ;;
        *)
            licenses >"$TARGET_BUILD_DIR/$UNLOCALIZED_RESOURCES_FOLDER_PATH/CoreLicenses.txt"
            xcrun clang -target "$target" -isysroot "$SDKROOT" -fapplication-extension \
                "$@" "$core"/arch/aarch64/*ios64.S -r -nostdlib -o "$out/mesh.o" ;;
    esac
}
packet_flow compile "$@"
