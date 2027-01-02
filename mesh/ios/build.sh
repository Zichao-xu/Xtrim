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
            # A common symbol would stay shared between the two copies below.
            xcrun clang -target "$target" -isysroot "$SDKROOT" -fapplication-extension -fno-common \
                "$@" "$core"/arch/aarch64/*ios64.S -r -nostdlib -o "$out/engine.o"
            # One copy runs the network, the other issues invitations beside it. Everything else
            # becomes local, so each has its own state, like the two processes on a computer.
            copy run _flow_run _flow_stop
            copy invite _flow_invite
            relocate "$out/run.o" "$out/invite.o" -o "$out/mesh.o"
            test "$(xcrun nm -gUj "$out/mesh.o" | sort | xargs)" = '_flow_invite _flow_run _flow_stop' ;;
    esac
}
relocate() { xcrun clang -target "$target" -isysroot "$SDKROOT" -r -nostdlib "$@"; }
copy() {
    name=$1
    shift
    for symbol in "$@"; do set -- "$@" "-Wl,-exported_symbol,$symbol"; shift; done
    relocate "$out/engine.o" "$@" -o "$out/$name.o"
}
packet_flow compile "$@"
