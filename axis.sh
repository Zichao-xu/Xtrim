#!/bin/sh
# Put the pinned AXIS core in axis/. AXIS_REPO names another repository, such as a local checkout.
set -eu
cd "$(dirname "$0")"
rev=46c3225ce68ee51dea86445b68982e81dc32353b
[ "$(git -C axis rev-parse HEAD 2>/dev/null)" = "$rev" ] && exit 0
[ -d axis/.git ] || git init -q axis
git -C axis fetch -q --depth 1 "${AXIS_REPO:-https://github.com/Zichao-xu/AXIS}" "$rev"
git -C axis checkout -q --detach "$rev"
