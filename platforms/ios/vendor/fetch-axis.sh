#!/bin/sh
# Prepare the exact AXIS source used by the iOS extension.
set -eu
cd "$(dirname "$0")"
rev=d3b2b8a6ca0b264272b9fac8b066b36f8e979ae1
sha=b8faaf817a98f0244051d894dfc2b9e7c82ebf756c83051246194d52cce4888d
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
