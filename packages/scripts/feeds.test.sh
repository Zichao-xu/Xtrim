#!/bin/bash
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Install from the signed site with each distribution's own client, in isolated roots.
# These roots have no shell for the install script; upgrade-lab.sh runs it on whole systems.
set -euo pipefail
site=$(realpath site)
tmp=$(mktemp -d)
trap 'sudo rm -rf "$tmp"' EXIT
mkdir -p "$tmp"/{rpm,arch,db,cache,alpine/etc/apk/keys}
cd "$tmp"
sed -e "s|https://zichao-xu.github.io/Xtrim|file://$site|g" "$site/xtrim.repo" > xtrim.repo
sudo dnf -y --releasever=1 --installroot="$tmp/rpm" --setopt=reposdir="$tmp" --disablerepo='*' --enablerepo=xtrim-preview list available xtrim
sudo rpm --root "$tmp/rpm" --import "$site/xtrim.asc"
sudo rpm --root "$tmp/rpm" --nodeps --noscripts -i "$site"/rpm/*.x86_64.rpm
rpm/usr/bin/xtrim version

sudo mkdir -m 700 gpg
sudo touch gpg/pubring.gpg
sudo gpg --homedir "$tmp/gpg" --batch --import "$site/xtrim.gpg"
sudo gpg --homedir "$tmp/gpg" --with-colons --list-keys | awk -F: '$1=="fpr" {print $10 ":6:"}' |
    sudo gpg --homedir "$tmp/gpg" --import-ownertrust
cat > pacman.conf <<CONF
[options]
Architecture = auto
SigLevel = Required DatabaseRequired
[xtrim]
Server = file://$site/arch/\$arch
CONF
sudo pacman --config "$tmp/pacman.conf" --root "$tmp/arch" --dbpath "$tmp/db" --cachedir "$tmp/cache" --gpgdir "$tmp/gpg" --noconfirm --noscriptlet -Sy xtrim
arch/usr/bin/xtrim version

cp "$site/xtrim.rsa.pub" alpine/etc/apk/keys/
sudo "$(command -v apk)" --root "$tmp/alpine" --initdb --no-cache --no-scripts -X "$site/alpine" add xtrim
alpine/usr/bin/xtrim version
