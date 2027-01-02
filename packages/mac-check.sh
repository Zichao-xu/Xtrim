#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Build and check everything that needs a Mac: the macOS programs, the iOS app and the Mac app. Run it before merging
# a change. packages/mac.sh runs it for a release. ci.yml covers the rest, without GitHub's Mac runners: they queue
# for so long that their jobs fail unstarted. FLUTTER names the pinned Flutter (see ci.yml) if it is not on PATH.
set -eu
cd "$(dirname "$0")/.."
export PATH="${FLUTTER:+$FLUTTER/bin:}$PATH" FLUTTER_SUPPRESS_ANALYTICS=true
version=$(sh packages/version.sh)
grep -q "ref: $(git -C "$(dirname "$(command -v flutter)")" rev-parse HEAD) " .github/workflows/ci.yml ||
    { echo "Not the Flutter that ci.yml pins" >&2; exit 1; }
tmp=$(mktemp -d) tests=
trap '[ -z "$tests" ] || kill "$tests" 2>/dev/null || :; rm -rf "$tmp"' EXIT

make all
bash cli/test-client.sh build
xcrun swift branding/GenerateAppIcon.swift --check
make test >"$tmp/test.log" 2>&1 & # beside the apps, which use none of its files
tests=$!
app() { # Flutter runs one command at a time
    flutter pub get --enforce-lockfile
    dart analyze
    flutter test --no-pub
}
(
    cd platforms/ios
    app
    clang -Wall -Werror -fobjc-arc -framework Foundation -framework NetworkExtension test/guard.m -o "$tmp/guard-test"
    "$tmp/guard-test"
    flutter build ios --release --no-codesign --no-pub --dart-define=XTRIM_RELEASE="$version"
    sh ios/export.sh
)
(cd platforms/macos && app && sh build.sh)
wait "$tests" || { tests=; cat "$tmp/test.log" >&2; exit 1; }
tests=
echo "Mac checks passed for $(git rev-parse --short HEAD)$([ -z "$(git status --porcelain)" ] || echo ' with uncommitted changes')"
