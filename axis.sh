#!/bin/sh
# Put the pinned AXIS core in axis/. AXIS_REPO names another repository, such as a local checkout.
set -eu
cd "$(dirname "$0")"
rev=90f1f9b5e19f68baf9274de6813114e2eb2b6b00 # v30
[ "$(git -C axis rev-parse HEAD 2>/dev/null)" = "$rev" ] && exit 0
[ -d axis/.git ] || git init -q axis
git -C axis fetch -q --depth 1 "${AXIS_REPO:-https://github.com/Zichao-xu/AXIS}" "$rev"
git -C axis checkout -q --detach "$rev"
