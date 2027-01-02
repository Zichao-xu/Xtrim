#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Release every platform from this Mac: test and build the macOS programs and the iOS app here, because GitHub's
# Mac runners queue too long, put them in a draft, start the Release workflow for everything else and, when
# it succeeds, sign and publish. Any failure stops before publication and leaves the draft.
# Run on a clean checkout of main. FLUTTER: see mac-check.sh.
set -eu
cd "$(dirname "$0")/.."
repo=Zichao-xu/Xtrim
version=$(sh packages/version.sh) tag=v$version
git fetch -q origin main
[ -z "$(git status --porcelain)" ] && [ "$(git rev-parse HEAD)" = "$(git rev-parse origin/main)" ] ||
    { echo "Not a clean checkout of main" >&2; exit 1; }
if gh release view "$tag" -R "$repo" >/dev/null 2>&1; then echo "$tag exists" >&2; exit 1; fi
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT

sh packages/mac-check.sh
make -C axis/platform/macos/kext clean package check
# Preserve the license shipped by the exact AXIS revision built here.
driver=axis/platform/macos/kext/build/axis-kext-darwin-arm64
cp axis/LICENSE "$driver/LICENSE"
cp -R axis/core/arch/licenses "$driver/notices"
ditto -c -k --keepParent "$driver" "$out/axis-kext-darwin-arm64.zip"
unzip -tq "$out/axis-kext-darwin-arm64.zip"
for arch in arm64 x86_64; do
    sh cli/build.sh darwin $arch "$out/client-darwin-$(echo $arch | sed s/x86_64/amd64/)" "$version"
done
python3 mesh/native/interop.py "$out/client-darwin-arm64"
[ "$(lipo -archs "$out/client-darwin-amd64")" = x86_64 ]

unzip -p "platforms/ios/build/Xtrim-Mesh-$version.0.0.zip" > "$out/Xtrim-iOS.ipa"
unzip -tq "$out/Xtrim-iOS.ipa"
gh release create "$tag" -R "$repo" "$out"/client-darwin-* "$out/Xtrim-iOS.ipa" "$out/axis-kext-darwin-arm64.zip" --draft \
    --target "$(git rev-parse HEAD)" --title "Xtrim $tag" --notes-file "docs/releases/$tag.md"
url=$(gh workflow run release.yml -R "$repo" --ref main | grep /actions/runs/) run=${url##*/}
echo "Waiting for $url"
gh run watch "$run" -R "$repo" --exit-status --interval 20 >/dev/null || {
    echo "Release failed. Nothing is public. Rerun its failed jobs, then: sh packages/publish.sh $run" >&2; exit 1; }
sh packages/publish.sh "$run"
