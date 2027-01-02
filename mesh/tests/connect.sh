#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
# Connect stands on its own: built without Mesh on the include path or the link line, it must
# still join two peers. Anything it takes from Mesh fails here.
set -eu
cd "$(dirname "$0")/../native"
if grep -nE '#include +["<][^">]*(\.\./|native/)' ../connect/*.[ch]; then
    echo 'Connect may include only its own files, the AXIS core and its libraries' >&2
    exit 1
fi
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
core=../../axis/core
mode=${1:-}
rounds=${2:-10} jobs=${3:-12} pair="${4:-} ${5:-}"
set --
# Negative controls for #45, #50 and the exchange between neighbors only.
# Only the temporary tree uses the old Connect. Requires local history.
case "$mode" in
    --roam-v66) base=c26b762; set -- -DROAM_V66 ;;
    --roam-v67) base=8d04181; set -- -DROAM_V67 ;;
    --exchange-v70) base=e9b23a7 ;;
    --matrix) base= ;; # every pair of networks: --matrix [ROUNDS] [JOBS] [A B]
    --matrix-v70) base=e9b23a7 ;;
    *) base= ;;
esac
if [ -n "$base" ]; then
    git -C ../.. archive "$base" mesh/connect > "$out/connect.tar"
    tar xf "$out/connect.tar" -C "$out"
    mkdir "$out/mesh/native"
    ln -s "$PWD/build" "$out/mesh/native/build"
    ln -s "$PWD/../tests" "$out/mesh/tests"
    ln -s "$PWD/../../axis" "$out/axis"
    cd "$out/mesh/native"
    case "$mode" in --roam-*) mode=--roam-only ;; esac
fi
. ../connect/deps.sh
case "$(uname -s)-$(uname -m)" in
    Darwin-arm64) set -- "$@" "$core"/arch/aarch64/*ios64.S ;;
    Darwin-x86_64) set -- "$@" "$core"/arch/x86_64/*macosx.S ;;
    Linux-aarch64) set -- "$@" "$core"/arch/aarch64/*linux64.S ;;
    Linux-x86_64) set -- "$@" "$core"/arch/x86_64/*elf.S ;;
esac
# The tests stand in for sendto, recvmsg and recvfrom. A fortified libc, the default on Ubuntu, would call
# its own recvfrom instead.
build() {
    name=$1
    shift
    cc -O1 -U_FORTIFY_SOURCE -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare -Werror=implicit-function-declaration \
        -Dsendto=wire_send -Drecvfrom=wire_receive -Drecvmsg=wire_recvmsg \
        -pthread -I"$core/include" -I"$core/src" -I"$core/arch/aarch64" -I"$core/arch/x86_64" -I../../axis/platform/kernel -I../../axis/third_party/mldsa-native/mldsa \
        -o "$out/$name" "../tests/$name.c" "$@" "$core"/src/*.c "$core/src/pq_asm.S"
}
case "$mode" in ""|--exchange-v70|--matrix*)
    build exchange -DCONNECT_TEST_LOOKUP -Dconnect=wire_connect -Dgetaddrinfo=wire_lookup -Dfreeaddrinfo=wire_forget -Dclock_gettime=wire_clock "$@"
    case "$mode" in --matrix*) "$out/exchange" matrix "$rounds" "$jobs" $pair; exit ;; esac
    rc=0
    "$out/exchange" > "$out/exchange.log" || rc=$?
    grep '^Exchange' "$out/exchange.log" || tail -20 "$out/exchange.log"
    if [ "$rc" != 0 ] || [ -n "$mode" ]; then exit "$rc"; fi
;;
esac
build connect -Dsendmsg=wire_sendmsg -Dgetifaddrs=wire_getifaddrs -Dfreeifaddrs=wire_freeifaddrs -Dif_nametoindex=wire_index "$@"
if [ -z "$mode" ] || [ "$mode" = --roam-only ]; then
    rc=0
    "$out/connect" --roam-only > "$out/roam.log" || rc=$?
    grep '^Roam ' "$out/roam.log"
    if [ "$rc" != 0 ] || [ -n "$mode" ]; then exit "$rc"; fi
fi
"$out/connect" ${mode:+"$mode"}
