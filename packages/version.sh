#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
set -eu
cd "$(dirname "$0")/.."
version=$(awk '/^version: / {split($2,v,"[.]"); if ($2 == v[1] ".0.0+" v[1] && v[1] ~ /^[0-9]+$/) print v[1]}' platforms/ios/pubspec.yaml)
test -n "$version"
printf '%s\n' "$version"
