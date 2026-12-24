#!/bin/sh
# Build Xtrim.app for this Mac with the programs inside. The result is signed for local use only.
set -eu
cd "$(dirname "$0")"
make -C .. all
FLUTTER_XCODE_ARCHS=$(uname -m) flutter build macos --release # the programs are for this processor only
app=build/macos/Build/Products/Release/Xtrim.app
mkdir -p "$app/Contents/Resources/bin"
cp ../build/xtrim ../build/xtrim-mesh ../build/axis "$app/Contents/Resources/bin/"
codesign --force --deep --sign - "$app"
codesign --verify --deep --strict "$app"
echo "app/$app"
