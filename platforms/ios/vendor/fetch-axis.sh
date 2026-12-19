#!/bin/sh
# Prepare the exact AXIS source used by both mobile platforms.
set -eu
cd "$(dirname "$0")"
rev=1febef022043e6047da0d2b3fcc73c0a7e7ab696
sha=528f24df0021d80ea3c74ad749ed5d07a4bc590ca863899dacf4f398057ff201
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
