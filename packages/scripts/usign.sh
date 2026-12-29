#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Build OpenWrt's signing tool from pinned source: usign.sh OUTPUT
set -eu
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
curl -fsSL --retry 3 https://codeload.github.com/openwrt/usign/tar.gz/c4c72b1b07945ee192361dc751291a7c98d6adcd -o "$work/src.tgz"
echo "d647f4978f56a159fe29c6888fadb1c008d0be52168c3215338f14bc47a3ae25  $work/src.tgz" | shasum -a 256 -c - >/dev/null
tar xzf "$work/src.tgz" -C "$work" --strip-components=1
cd "$work"
cc -O2 -std=gnu99 -w ed25519.c edsign.c f25519.c fprime.c sha512.c main.c base64.c -o "$1"
