#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only

# Preserve both entitlement templates for a subsequent device signature.
set -eu
cd "$(dirname "$0")/.."
dir=$(mktemp -d "$PWD/build/export.XXXXXX")
trap 'rm -rf "$dir"' EXIT
name=Xtrim-Mesh-$(plutil -extract CFBundleShortVersionString raw build/ios/iphoneos/Runner.app/Info.plist)
app="$dir/Payload/Xtrim.app"
ext="$app/PlugIns/AxisTunnel.appex"
ditto build/ios/iphoneos/Runner.app "$app"
test -s "$ext/CoreLicenses.txt"
# Debug symbols name the build machine's folders.
strip -S "$app/Runner" "$ext/AxisTunnel"
for f in "$app"/Frameworks/*.framework; do
    codesign --force --sign - --timestamp=none "$f"
done
for f in "$ext" "$app"; do
    codesign --force --sign - --timestamp=none --entitlements ios/Tunnel/Axis.entitlements "$f"
done
(cd "$dir" && zip -qry $name.ipa Payload)
unzip -q "$dir/$name.ipa" -d "$dir/check"
app="$dir/check/Payload/Xtrim.app"
ext="$app/PlugIns/AxisTunnel.appex"
codesign --verify --deep --strict "$app"
for f in "$ext" "$app"; do
    test -n "$(plutil -extract CFBundleName raw -expect string "$f/Info.plist")"
    codesign -d --entitlements - "$f" | grep -q 'packet-tunnel-provider'
done
if grep -rqa "$HOME" "$app"; then
    echo "A path of this machine is left in the package" >&2
    exit 1
fi
for key in CFBundleShortVersionString CFBundleVersion; do
    test "$(plutil -extract "$key" raw "$app/Info.plist")" = "$(plutil -extract "$key" raw "$ext/Info.plist")"
done
id=$(plutil -extract CFBundleIdentifier raw "$app/Info.plist")
case "$(plutil -extract CFBundleIdentifier raw "$ext/Info.plist")" in
    "$id".*) ;;
    *) exit 1 ;;
esac
zip -jq0 "$dir/$name.zip" "$dir/$name.ipa"
mv "$dir/$name.zip" build/
shasum -a 256 "build/$name.zip"
