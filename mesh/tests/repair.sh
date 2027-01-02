#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
set -eu
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
case "$(uname -s)" in Darwin) gc=-Wl,-dead_strip ;; *) gc=-Wl,--gc-sections ;; esac
cc -Wall -Wextra -O1 -ffunction-sections -fdata-sections "$gc" -DXTRIM_RECORDS \
    -Imesh/native -Imesh/connect -Iaxis/core/include -Iaxis/core/src -Iaxis/platform/kernel \
    mesh/tests/repair.c mesh/connect/net.c axis/core/src/link.c axis/core/src/handshake.c \
    axis/core/src/pq.c axis/core/src/pq_asm.S -o "$out/test"
"$out/test"
