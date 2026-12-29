#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Sign the packages in downloads/ into site/. The private keys come from packages/keys.sh.
set -euo pipefail
umask 077
keys=$(mktemp -d)
trap 'gpgconf --homedir "$keys/gnupg" --kill gpg-agent || true; rm -rf "$keys"' EXIT
mkdir "$keys/gnupg"
printf '%s\n' "$XTRIM_OPKG_KEY" > "$keys/opkg.key"
printf '%s\n' "$XTRIM_APK_KEY" > "$keys/apk.key"
printf '%s\n' "$XTRIM_GPG_KEY" | gpg --homedir "$keys/gnupg" --batch --import
unset XTRIM_OPKG_KEY XTRIM_APK_KEY XTRIM_GPG_KEY
export XTRIM_SIGNING_DIR="$keys"
export XTRIM_FEED_URL=https://zichao-xu.github.io/Xtrim
umask 022
python3 packages/scripts/feeds.py "$1" downloads site
(cd site && sha256sum --quiet -c SHA256SUMS)
