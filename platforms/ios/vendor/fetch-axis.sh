#!/bin/sh
# Prepare the exact AXIS source used by both mobile platforms.
set -eu
cd "$(dirname "$0")"
rev=27d9cab34370731164d9ef5b4e168d111dfdba33
sha=f343024660153fa78bf2eda651a618cef08320efd67bba431b3a80d774a65002
if [ -d axis ]; then
    [ "$(cat axis/.revision)" = "$rev" ] && exit 0
    echo 'Move the old vendor/axis cache aside and retry.' >&2
    exit 1
fi
tmp=$(mktemp -d .fetch-XXXXXX)
trap 'rm -rf "$tmp"' EXIT
curl -fsSL --retry 3 "https://codeload.github.com/Zichao-xu/AXIS/tar.gz/$rev" -o "$tmp/source.tar.gz"
echo "$sha  $tmp/source.tar.gz" | shasum -a 256 -c -
mkdir "$tmp/source"
tar -xzf "$tmp/source.tar.gz" -C "$tmp/source" --strip-components=1
echo "$rev" >"$tmp/source/.revision"
mv "$tmp/source" axis
