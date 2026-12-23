#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -r "$d"' EXIT
xxd -i -n pinned axis.pem >"$d/pinned.h"
cc -std=c11 -Wall -Wextra -I"$d" test.c -framework Security -framework CoreFoundation -lcurl -lresolv -o "$d/test"
"$d/test" "$d"
