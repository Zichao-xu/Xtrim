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
set --
# Negative control for #45: same two peers with the entire v66 Connect.
# Requires local history. Only the temporary tree uses the old code.
if [ "$mode" = --roam-v66 ]; then
    git -C ../.. archive c26b762 mesh/connect > "$out/v66.tar"
    tar xf "$out/v66.tar" -C "$out"
    mkdir "$out/mesh/native"
    ln -s "$PWD/build" "$out/mesh/native/build"
    ln -s "$PWD/../tests" "$out/mesh/tests"
    ln -s "$PWD/../../axis" "$out/axis"
    cd "$out/mesh/native"
    set -- -DROAM_V66
    mode=--roam-only
fi
. ../connect/deps.sh
case "$(uname -s)-$(uname -m)" in
    Darwin-arm64) set -- "$@" "$core"/arch/aarch64/*ios64.S ;;
    Darwin-x86_64) set -- "$@" "$core"/arch/x86_64/*macosx.S ;;
    Linux-aarch64) set -- "$@" "$core"/arch/aarch64/*linux64.S ;;
    Linux-x86_64) set -- "$@" "$core"/arch/x86_64/*elf.S ;;
esac
# connect.c stands in for sendto, recvmsg and recvfrom. A fortified libc, the default on Ubuntu, would call
# its own recvfrom instead.
cc -O1 -U_FORTIFY_SOURCE -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare -Werror=implicit-function-declaration \
    -Dsendto=wire_send -Drecvfrom=wire_receive -Drecvmsg=wire_recvmsg -pthread -I"$core/include" -I"$core/src" -I"$core/arch/aarch64" -I"$core/arch/x86_64" -I../../axis/platform/kernel -I../../axis/third_party/mldsa-native/mldsa \
    -o "$out/connect" ../tests/connect.c "$@" "$core"/src/*.c "$core/src/pq_asm.S"
if [ -z "$mode" ] || [ "$mode" = --roam-only ]; then
    rc=0
    "$out/connect" --roam-only > "$out/roam.log" || rc=$?
    grep '^Roam ' "$out/roam.log"
    if [ "$rc" != 0 ] || [ -n "$mode" ]; then exit "$rc"; fi
fi
"$out/connect" ${mode:+"$mode"}
