#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Build the installed program from Mesh, Connect and the pinned AXIS checkout.
# Usage: cli/build.sh darwin|linux|windows CPU [output [version]]
set -eu
os=$1 cpu=$2 target=${3:-build/xtrim} version=${4:-dev}
case "$target" in /*) ;; *) target="$PWD/$target" ;; esac
cd "$(dirname "$0")/../mesh/native"
core=../../axis/core
out=build/pq/$os-$cpu
mkdir -p "$out" "$(dirname "$target")"

# The core headers precede platform shims on every target.
opt=-O2
[ "$os" != linux ] || opt=-Os # Fit both static bundles within the 500 kB archive budget.
set -- "$opt" -Wall -I. -I../../axis/third_party/mldsa-native/mldsa -I"$core/include" -I"$core/src" \
    -I"$core/arch/aarch64" -I"$core/arch/x86_64" -I../../axis/platform/kernel
case "$os" in
    darwin|linux)
        set -- "$@" -I../../axis/platform/linux/kmod -Wextra -Wno-unused-parameter -o "$target" \
            "$core"/src/*.c "$core/src/pq_asm.S" ;;
    windows)
        set -- "$@" -I../../axis/platform/windows/compat -isystem "$core/build/sdk/wintun/include" \
            -o "$target" "$core"/src/*.c ;;
esac
case "$os-$cpu" in
    darwin-arm64) set -- "$@" "$core"/arch/aarch64/*ios64.S ;;
    darwin-x86_64) set -- "$@" "$core"/arch/x86_64/*macosx.S ;;
    linux-aarch64) set -- "$@" -mcpu=cortex_a53 "$core"/arch/aarch64/*linux64.S ;;
    linux-x86_64) set -- "$@" "$core"/arch/x86_64/*elf.S ;;
    windows-amd64)
        cpu=x86_64
        make -C "$core" build/axis.exe
        set -- "$@" "$core"/build/win/*-win.obj ;;
    windows-arm64)
        cpu=aarch64
        make -C "$core" build/arm64/axis.exe
        set -- "$@" "$core"/arch/aarch64/*-win64.S "$core/src/pq_asm.S" ;;
    *) echo "Unknown Xtrim target $os-$cpu" >&2; exit 2 ;;
esac

. ./deps.sh
set -- "$@" exit_dns.c "-DVERSION=\"$version\"" "-DAXIS_VERSION=\"$(git -C ../../axis rev-parse --short=12 HEAD)\"" \
    ../../cli/main.c ../../cli/engine.c
case "$os" in
    darwin) cc -arch "$cpu" -mmacosx-version-min=14.0 -Wno-unused-function -Wl,-dead_strip \
        -framework SystemConfiguration -framework CoreFoundation "$@" ;;
    # C never unwinds here. Without the tables the package is 16 kB smaller.
    linux) zig cc -target "$cpu-linux-musl" -fno-unwind-tables -fno-asynchronous-unwind-tables \
        -ffunction-sections -fdata-sections -s -static -pthread -Wl,--gc-sections "$@" ;;
    windows) zig cc -target "$cpu-windows-gnu" -s -Wno-pointer-sign -Werror=implicit-function-declaration \
        -D_WIN32_WINNT=0x0a00 "$@" -lws2_32 -liphlpapi -lbcrypt -ladvapi32 -lcrypt32 -lfwpuclnt -lole32 -luuid ;;
esac
