#!/bin/sh
# Put the pinned AXIS core in axis/. AXIS_REPO names another repository, such as a local checkout.
set -eu
cd "$(dirname "$0")"
rev=750f70b5416b7d9c3227f31475a96f80e8763f88
[ "$(git -C axis rev-parse HEAD 2>/dev/null)" = "$rev" ] && exit 0
[ -d axis/.git ] || git init -q axis
git -C axis fetch -q --depth 1 "${AXIS_REPO:-https://github.com/Zichao-xu/AXIS}" "$rev"
git -C axis checkout -q --detach "$rev"
