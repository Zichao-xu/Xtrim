#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Put the pinned AXIS core in axis/. AXIS_REPO names another repository, such as a local checkout.
set -eu
cd "$(dirname "$0")"
rev=0f0f631aec4ae1509466bf4e933571052526ab4e # the v60 to v62 core with the Windows endpoint fix, AXIS branch xtrim-63
patch=$PWD/patches/axis-loss-link.patch # Mesh repair and E061: patches/README.md
applied() { git -C axis apply --check -R "$patch" 2>/dev/null; }
if [ "$(git -C axis rev-parse HEAD 2>/dev/null)" != "$rev" ]; then
    [ -d axis/.git ] || git init -q axis
    if applied; then git -C axis apply -R "$patch"; fi
    git -C axis fetch -q --depth 1 "${AXIS_REPO:-https://github.com/Zichao-xu/AXIS}" "$rev"
    git -C axis checkout -q --detach "$rev"
fi
# Update the two generated E061 files in cached v71 trees only if both
# exactly match the previous patch. Never overwrite local driver edits.
cached_coder() {
    case "$(git -C axis hash-object platform/kernel/klink.c platform/kernel/klink.h 2>/dev/null)" in
        "71456a790a6941f18007be4af2580e86fd576d0c
f5a197d9a186a73c075c99578e78835a443d4394"|"a9cbdf419fd7d3e268bd3edda590c451be788c94
cfc20c34bd8a868396d33233f2f5d258d472d6b8"|"e563181064479384763c156b98439ac74275c444
14436edde6ee797ded3e2fc92d372a3b1ef35926"|"db4fc39b03c3654ba6df9fb288047929ff003bf5
a1989c77263f7ea3e5f430a9295244a9900cc208") return 0 ;;
        *) return 1 ;;
    esac
}
if ! applied && cached_coder; then
    files='platform/kernel/klink.[ch]'
    git -C axis apply --check -R --exclude="$files" "$patch"
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
    (cd "$tmp" && git apply --no-index --include="$files" "$patch")
    cp "$tmp"/platform/kernel/klink.[ch] axis/platform/kernel/
fi
applied || git -C axis apply --whitespace=nowarn "$patch" ||
    { echo "axis/ is not the pinned AXIS with this patch: save your changes and remove it" >&2; exit 1; }
