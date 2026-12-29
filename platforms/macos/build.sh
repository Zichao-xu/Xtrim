#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only

# Build Xtrim.app for this Mac with the programs inside. The result is signed for local use only.
set -eu
cd "$(dirname "$0")"
make -C ../.. all
version=$(sh ../../packages/version.sh)
FLUTTER_XCODE_ARCHS=$(uname -m) flutter build macos --release --dart-define=XTRIM_RELEASE="$version" # the programs are for this processor only
app=build/macos/Build/Products/Release/Xtrim.app
mkdir -p "$app/Contents/Resources/bin"
cp ../../build/xtrim "$app/Contents/Resources/bin/"
sh ../../packages/notices.sh >"$app/Contents/Resources/CoreLicenses.txt"
codesign --force --deep --sign - "$app"
codesign --verify --deep --strict "$app"
echo "platforms/macos/$app"
