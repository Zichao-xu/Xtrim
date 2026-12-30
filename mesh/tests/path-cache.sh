#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
set -eu
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
for name in path-cache exit-check path-size; do
    cc -Wall -Wextra -O1 -Imesh/native -Imesh/connect -Iaxis/core/include -Iaxis/core/src -Iaxis/platform/kernel \
        mesh/tests/"$name".c mesh/connect/net.c axis/core/src/pq.c axis/core/src/pq_asm.S -o "$out/check"
    (cd "$out" && ./check)
done
