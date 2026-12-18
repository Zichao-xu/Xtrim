#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -r "$d"' EXIT
for file in ./*.go engineupdate/*.go go.mod ../mesh/native/*.go; do
    if [ -e "$file" ]; then echo "Unexpected non-C client source: $file" >&2; exit 1; fi
done
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer test.c -o "$d/test"
"$d/test"
if [ "$(uname -s)" = Darwin ]; then sh engineupdate/test.sh; fi
