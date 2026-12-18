#!/bin/sh
set -eu
cd "$(dirname "$0")"
core=../../core
out=build/pq/windows-$1
mkdir -p "$out"
case "$1" in
    amd64) cpu=x86_64
 \
       make -C "$core" build/axis-tun.exe
 \
       set -- "$core"/build/win/*-win.obj ;;
    arm64) cpu=aarch64
 \
       make -C "$core" build/arm64/axis-tun.exe
 \
       set -- "$core"/arch/aarch64/*-win64.S "$core/src/pq_asm.S" ;;
    *) exit 2 ;;
esac
. ./deps.sh
zig cc -target "$cpu-windows-gnu" -Os -s -Wall -Wno-pointer-sign -Werror=implicit-function-declaration \
    -DAXIS_MESH_ENGINE -D_WIN32_WINNT=0x0a00 \
    -I. -I../../third_party/mldsa-native/mldsa -I"$core/include" -I"$core/src" \
    -I"$core/arch/aarch64" -I"$core/arch/x86_64" -I../../platform/kernel \
    -I../../platform/windows/compat -isystem "$core/build/sdk/wintun/include" \
    -o "$out/axis-mesh.exe" win_engine.c "$core"/src/*.c "$@" \
    -lws2_32 -liphlpapi -lbcrypt -ladvapi32 -lcrypt32 -lole32 -luuid
