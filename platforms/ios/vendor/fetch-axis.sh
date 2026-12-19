#!/bin/sh
# Prepare the exact AXIS source used by the iOS extension.
set -eu
cd "$(dirname "$0")"
rev=765d37c44226e7f5e2198bdde28f1a4c02ae2280
sha=3a42315cfc32117cda12fef0f20b0dd4f997b29d88df6e39281c893fd4f854ff
stamp="$rev-$(shasum -a 256 ios.patch | cut -c1-12)"
if [ -d axis ]; then
    [ "$(cat axis/.revision)" = "$stamp" ] && exit 0
    echo 'Move the old vendor/axis cache aside and retry.' >&2
    exit 1
fi
tmp=$(mktemp -d .fetch-XXXXXX)
trap 'rm -rf "$tmp"' EXIT
curl -fsSL --retry 3 "https://codeload.github.com/Zichao-xu/AXIS/tar.gz/$rev" -o "$tmp/source.tar.gz"
echo "$sha  $tmp/source.tar.gz" | shasum -a 256 -c -
mkdir "$tmp/source"
tar -xzf "$tmp/source.tar.gz" -C "$tmp/source" --strip-components=1
patch -s -f -p1 -d "$tmp/source" <ios.patch
echo "$stamp" >"$tmp/source/.revision"
mv "$tmp/source" axis
