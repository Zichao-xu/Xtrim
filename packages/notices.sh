#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# The pinned engine and the product can have different license terms.
# Use the exact files from the build inputs. Mobile hosts need a single text file.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-}
if [ -n "$out" ]; then mkdir -p "$out/notices"; fi
include() {
    test -s "$root/$1"
    if [ -n "$out" ]; then
        cp "$root/$1" "$out/$2"
    else
        printf '\n--- %s ---\n' "$2"
        cat "$root/$1"
    fi
}
include LICENSE LICENSE
include mesh/native/NOTICE NOTICE
include LICENSING.md LICENSING.md
include LICENSES/MIT.txt notices/Mesh
include mesh/native/notices/Apache-2.0-historical notices/Apache-2.0
include LICENSES/GPL-2.0-only.txt notices/GPL-2.0-only
include axis/LICENSE notices/AXIS
for lib in mlkem-native mldsa-native; do include "axis/third_party/$lib/LICENSE" "notices/$lib"; done
for lib in BoringSSL OpenSSL; do include "axis/core/arch/licenses/$lib" "notices/$lib"; done
for lib in libjuice miniupnpc argon2; do include "mesh/native/notices/$lib" "notices/$lib"; done
