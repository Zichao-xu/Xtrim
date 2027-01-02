# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# One implementation of Connect and one of Mesh for every target.
. ../connect/deps.sh
set -- "$@" -DXTRIM_RECORDS
set -- "$@" main.c keys.c lan.c transport.c hub.c node.c

fetch phc-winner-argon2 20190702 daf972a89577f8772602bf2eb38b6a3dd3d922bf5724d45e7f9589b5e830442c P-H-C
set -- "$@" -DARGON2_NO_THREADS -I"$dir/include" -I"$dir/src" "$dir/src/argon2.c" \
    "$dir/src/core.c" "$dir/src/encoding.c" "$dir/src/ref.c" "$dir/src/blake2/blake2b.c"
