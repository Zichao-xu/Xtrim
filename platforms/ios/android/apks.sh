#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only

# Build all sideload variants together so they have the same app and AXIS revision.
set -eu
cd "$(dirname "$0")/.."
version=$(sh ../../packages/version.sh)
flutter build apk --release --no-pub --target-platform android-arm64,android-x64 --split-per-abi "$@" --dart-define=XTRIM_RELEASE="$version"

cd build/app/outputs/flutter-apk
# The manifest includes the version code. Sideloading must work in both directions.
manifest=$(unzip -p app-release.apk AndroidManifest.xml | shasum -a 256)
check() {
    apk=$1
    shift
    unzip -tq "$apk"
    if [ "$(unzip -p "$apk" AndroidManifest.xml | shasum -a 256)" != "$manifest" ]; then
        echo "Manifest mismatch in $apk" >&2
        exit 1
    fi
    actual=$(unzip -Z1 "$apk" | awk -F/ '$1 == "lib" && $2 != "" { print $2 }' | LC_ALL=C sort -u)
    expected=$(printf '%s\n' "$@")
    if [ "$actual" != "$expected" ]; then
        echo "Unexpected ABI set in $apk: $actual (expected $expected)" >&2
        exit 1
    fi
    for abi do
        for lib in flutter app axis invite; do
            unzip -p "$apk" "lib/$abi/lib$lib.so" >/dev/null
        done
    done
}
check app-release.apk arm64-v8a x86_64
check app-arm64-v8a-release.apk arm64-v8a
check app-x86_64-release.apk x86_64
