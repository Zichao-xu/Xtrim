#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
set -eu
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cases='path-cache exit-check resolver exit-metrics path-size introduction relay-choice live-status packet-info hidden-index path-selection'
if [ "${1:-}" = --intro-only ]; then cases=introduction; fi
for name in $cases; do
    set --
    if [ "$name" = introduction ] || [ "$name" = relay-choice ] || [ "$name" = hidden-index ] || [ "$name" = path-selection ]; then
        # Keep the actual candidate or roster checks, without opening sockets.
        case "$(uname -s)" in Darwin) gc=-Wl,-dead_strip ;; *) gc=-Wl,--gc-sections ;; esac
        set -- -ffunction-sections -fdata-sections "$gc" -Wno-unused-function -Wno-unused-parameter
        case "$name" in
            introduction) set -- "$@" -Dgetifaddrs=lab_interfaces -Dfreeifaddrs=lab_free mesh/connect/paths.c ;;
            relay-choice) set -- "$@" -Iaxis/third_party/mldsa-native/mldsa mesh/native/lan.c ;;
            path-selection) set -- "$@" axis/core/src/handshake.c ;;
        esac
    fi
    cc -Wall -Wextra -O1 -Imesh/native -Imesh/connect -Iaxis/core/include -Iaxis/core/src -Iaxis/platform/kernel \
        mesh/tests/"$name".c mesh/connect/net.c axis/core/src/pq.c axis/core/src/pq_asm.S "$@" -o "$out/check"
    (cd "$out" && ./check)
done
