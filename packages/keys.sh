#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Create Xtrim's package signing keys once and store them in this repository's GitHub settings.
# The private keys stay in ~/.local/share/xtrim-keys and are never printed: back that folder up.
# "keys.sh DIR" only creates a set of keys in DIR, for tests.
set -eu
umask 077
root=$(cd "$(dirname "$0")/.." && pwd)
repo=Zichao-xu/Xtrim
keys=${1:-$HOME/.local/share/xtrim-keys}
for tool in gpg openssl cc curl gh; do
    command -v $tool >/dev/null || { echo "Install $tool first." >&2; exit 1; }
done
if [ ! -f "$keys/complete" ]; then
    [ ! -e "$keys" ] || { echo "$keys is incomplete. Look at it before removing it." >&2; exit 1; }
    mkdir -p "$keys/public"
    tmp=$(mktemp -d /tmp/xtrim.XXXXXX)
    trap 'gpgconf --homedir "$tmp" --kill gpg-agent; rm -rf "$tmp"' EXIT
    gpg --homedir "$tmp" --batch --quiet --passphrase '' --quick-generate-key 'Xtrim Packages' rsa4096 sign never
    gpg --homedir "$tmp" --batch --armor --export-secret-keys >"$keys/XTRIM_GPG_KEY"
    gpg --homedir "$tmp" --batch --armor --export >"$keys/public/xtrim.asc"
    openssl genrsa -out "$keys/XTRIM_APK_KEY" 4096 2>/dev/null
    openssl rsa -in "$keys/XTRIM_APK_KEY" -pubout -out "$keys/public/xtrim.pem" 2>/dev/null
    sh "$root/packages/scripts/usign.sh" "$tmp/usign"
    "$tmp/usign" -G -c 'Xtrim packages' -s "$keys/XTRIM_OPKG_KEY" -p "$keys/public/xtrim.pub"
    touch "$keys/complete"
fi
[ $# = 0 ] || exit 0
echo "Keys are in $keys"
# Signing happens on main only.
gh api -X PUT "repos/$repo/environments/github-pages" --silent --input - <<'JSON'
{"deployment_branch_policy": {"protected_branches": false, "custom_branch_policies": true}}
JSON
gh api "repos/$repo/environments/github-pages/deployment-branch-policies" --jq '.branch_policies[].name' | grep -qx main ||
    gh api -X POST "repos/$repo/environments/github-pages/deployment-branch-policies" -f name=main --silent
gh api "repos/$repo/pages" --silent 2>/dev/null || gh api -X POST "repos/$repo/pages" -f build_type=workflow --silent
for name in XTRIM_GPG_KEY XTRIM_APK_KEY XTRIM_OPKG_KEY; do
    gh secret set "$name" --env github-pages -R "$repo" <"$keys/$name"
done
umask 022
for file in xtrim.asc xtrim.pem xtrim.pub; do cat "$keys/public/$file" >"$root/packages/feeds/$file"; done
echo "Done. The public keys are in packages/feeds, ready to commit."
