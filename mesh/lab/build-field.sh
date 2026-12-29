#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
set -eu
cd "$(dirname "$0")/../.."
target=$1
program=${2:-field-pair}
case "$program" in field-pair|port-trials) ;; *) exit 2 ;; esac
# port-trials includes paths.c itself, to reach its probes.
case "$program" in field-pair) connect=mesh/connect/paths.c ;; *) connect= ;; esac
out=mesh/native/build/pq/$target
mkdir -p "$out"
case "$target" in
    aarch64-linux-musl) set -- -mcpu=cortex_a53 axis/core/arch/aarch64/*linux64.S ;;
    x86_64-linux-musl) set -- axis/core/arch/x86_64/*elf.S ;;
    *) exit 2 ;;
esac
zig cc -target "$target" -Os -s -static -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Imesh/connect -Imesh/native -Iaxis/third_party/mldsa-native/mldsa -Iaxis/core/include -Iaxis/core/src \
    -Iaxis/core/arch/aarch64 -Iaxis/core/arch/x86_64 -Iaxis/platform/kernel -o "$out/$program" \
    "mesh/lab/$program.c" mesh/native/keys.c mesh/connect/net.c mesh/connect/stun.c $connect axis/core/src/*.c axis/core/src/pq_asm.S "$@"
