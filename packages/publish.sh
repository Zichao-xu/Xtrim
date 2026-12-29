#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Finish the draft that the Release workflow made: sign the Android packages with the key kept on this Mac,
# publish every platform together and start the package feeds. RUN names another Release run than the last good one.
# Usage: sh packages/publish.sh [RUN]
set -eu
cd "$(dirname "$0")/.."
version=$(sh packages/version.sh) tag=v$version
keys=${XTRIM_ANDROID_KEYS:-$HOME/.local/share/xtrim-android-signing}
cert=0345d69f6d497246807e7585aaee5f6e5970f8e9af13eb8d2774fa82fbfff7ca # installed apps only accept this one
tools=$(ls -d "${ANDROID_HOME:-$HOME/Library/Android/sdk}"/build-tools/* | tail -1)
export JAVA_HOME="${JAVA_HOME:-$(brew --prefix openjdk@17)/libexec/openjdk.jdk/Contents/Home}" # for apksigner
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

run=${1:-$(gh run list -w release.yml -b main -s success -L 1 --json databaseId -q '.[0].databaseId')}
[ "$(gh release view "$tag" --json isDraft,targetCommitish -q '"\(.isDraft) \(.targetCommitish)"')" = \
    "true $(gh run view "$run" --json headSha -q .headSha)" ] ||
    { echo "$tag is not the draft of Release run $run" >&2; exit 1; }
gh run download "$run" -n android -D "$tmp/apk"
gh release download "$tag" -D "$tmp/out"
guide=$PWD/packages/scripts/downloads.py
cd "$tmp/out"
grep -v 'Xtrim-Android' SHA256SUMS > "$tmp/sums" && mv "$tmp/sums" SHA256SUMS
shasum -a 256 --quiet -c SHA256SUMS
for pair in app-release:Xtrim-Android app-arm64-v8a-release:Xtrim-Android-arm64 app-x86_64-release:Xtrim-Android-x86_64; do
    apk=${pair#*:}.apk
    "$tools/apksigner" sign --ks "$keys/xtrim-release.p12" --ks-pass "file:$keys/store.pass" \
        --v4-signing-enabled false --out "$apk" "$tmp/apk/${pair%%:*}.apk"
    "$tools/apksigner" verify --print-certs "$apk" | grep -q "SHA-256 digest: $cert"
    "$tools/aapt" dump badging "$apk" | grep -q "versionCode='$version' "
    shasum -a 256 "$apk" >> SHA256SUMS
done
gh release upload "$tag" -R Zichao-xu/Xtrim --clobber Xtrim-Android*.apk SHA256SUMS
gh release view "$tag" -R Zichao-xu/Xtrim --json tagName,assets,body > "$tmp/release.json"
python3 "$guide" < "$tmp/release.json" > "$tmp/notes.md"
gh release edit "$tag" -R Zichao-xu/Xtrim --notes-file "$tmp/notes.md" --draft=false --latest
gh workflow run feeds.yml -R Zichao-xu/Xtrim --ref main -f version="$version"
