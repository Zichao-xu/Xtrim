# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Sourced in mesh/native by both mobile hosts. The OS owns DNS.
. ./deps.sh
core=../../axis/core
set -- "$@" -I. -I../ios -I../../axis/third_party/mldsa-native/mldsa -I"$core/include" \
    "-DXTRIM_SCORE_VERSION=\"$(sh ../../packages/version.sh)\"" \
    -I"$core/src" -I"$core/tools" -I../../axis/platform/kernel \
    "-DAXIS_BUILD=\"$(git -C ../../axis rev-parse --short=12 HEAD)\"" -DAXIS_PACKET_FLOW \
    -Os -ffunction-sections -fdata-sections
# Keep native sources in link order, after the caller's host inputs.
packet_flow() {
    "$@" ../ios/flow.c "$core"/src/*.c "$core/src/pq_asm.S"
}

licenses() {
    sh ../../packages/notices.sh
}
