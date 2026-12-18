#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
target=$1
program=${2:-field-pair}
case "$program" in field-pair|port-trials) ;; *) exit 2 ;; esac
out=mesh/native/build/pq/$target
mkdir -p "$out"
case "$target" in
    aarch64-linux-musl) set -- -mcpu=cortex_a53 core/arch/aarch64/*linux64.S ;;
    x86_64-linux-musl) set -- core/arch/x86_64/*elf.S ;;
    *) exit 2 ;;
esac
zig cc -target "$target" -Os -s -static -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Imesh/native -Ithird_party/mldsa-native/mldsa -Icore/include -Icore/src \
    -Icore/arch/aarch64 -Icore/arch/x86_64 -o "$out/$program" \
    "mesh/lab/$program.c" mesh/native/keys.c mesh/native/stun.c mesh/native/transport.c mesh/native/hubkey.c core/src/*.c core/src/pq_asm.S "$@"
