#!/usr/bin/env bash
set -euo pipefail
umask 077
keys=$(mktemp -d)
trap 'gpgconf --homedir "$keys/gnupg" --kill gpg-agent || true; rm -rf "$keys"' EXIT
mkdir "$keys/gnupg"
printf '%s\n' "$AXIS_OPKG_SECRET" > "$keys/opkg.key"
printf '%s\n' "$AXIS_APK_SECRET" > "$keys/axis.rsa"
unset AXIS_OPKG_SECRET AXIS_APK_SECRET
printf '%s\n' "$AXIS_APT_SECRET" | gpg --homedir "$keys/gnupg" --batch --import
unset AXIS_APT_SECRET
cp packages/feeds/axis.pub "$keys/opkg.pub"
export AXIS_SIGNING_DIR="$keys"
export AXIS_APT_FINGERPRINT=C44041D18115C5ED7ACF756234BC9E6B8D8FEF85
export AXIS_FEED_URL=https://zichao-xu.github.io/AXIS
umask 022
python3 packages/scripts/feeds.py "$FEED_TAG" downloads site
bash packages/scripts/engine-feed.sh "$FEED_TAG"
(cd site && sha256sum -c SHA256SUMS && sha256sum -c ../packages/feeds/keys.sha256)
