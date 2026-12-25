#!/bin/sh
# Put the pinned AXIS core in axis/. AXIS_REPO names another repository, such as a local checkout.
set -eu
cd "$(dirname "$0")"
rev=90f1f9b5e19f68baf9274de6813114e2eb2b6b00 # v30
patch=$PWD/patches/axis-loss-link.patch # experimental loss repair, off by default: patches/README.md
applied() { git -C axis apply --check -R "$patch" 2>/dev/null; }
if [ "$(git -C axis rev-parse HEAD 2>/dev/null)" != "$rev" ]; then
    [ -d axis/.git ] || git init -q axis
    if applied; then git -C axis apply -R "$patch"; fi
    git -C axis fetch -q --depth 1 "${AXIS_REPO:-https://github.com/Zichao-xu/AXIS}" "$rev"
    git -C axis checkout -q --detach "$rev"
fi
applied || git -C axis apply --whitespace=nowarn "$patch" ||
    { echo "axis/ is not the pinned AXIS with this patch: save your changes and remove it" >&2; exit 1; }
