#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -r "$d"' EXIT
for file in ./*.go go.mod ../mesh/native/*.go; do
    if [ -e "$file" ]; then echo "Unexpected non-C client source: $file" >&2; exit 1; fi
done
# Hosts may depend on the Mesh entry points. Shared native code must be
# buildable without the desktop command or an application's source tree.
set -- ../mesh/native/deps.sh
if [ -f ../mesh/ios/packet-flow.sh ]; then set -- "$@" ../mesh/ios/packet-flow.sh; fi
if grep -nE '#[[:space:]]*include.*(cli|platforms)/' ../mesh/native/*.[ch] ../mesh/connect/*.[ch] ||
   grep -nE 'cli/|exit_dns[.]c' "$@"; then
    echo "Host dependency in shared Mesh sources" >&2
    exit 1
fi
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer test.c -o "$d/test"
"$d/test"
