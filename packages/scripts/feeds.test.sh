#!/bin/bash
# Exercise repository clients only when publisher code changes. Use isolated roots.
set -euo pipefail
site=$(realpath site)
tmp=$(mktemp -d)
trap 'sudo rm -rf "$tmp"' EXIT
mkdir -p "$tmp"/{rpm,arch,db,cache,alpine/etc/apk/keys}
cd "$tmp"
sed -e "s|https://zichao-xu.github.io/AXIS|file://$site|g" "$site/axis.repo" > axis.repo
sudo dnf -y --releasever=1 --installroot="$tmp/rpm" --setopt=reposdir="$tmp" --disablerepo='*' --enablerepo=axis-preview list available axis
sudo rpm --root "$tmp/rpm" --import "$site/axis.asc"
sudo rpm --root "$tmp/rpm" --nodeps -i "$site"/rpm/*.x86_64.rpm
rpm/usr/bin/axis version

sudo mkdir -m 700 gpg
sudo touch gpg/pubring.gpg
sudo gpg --homedir "$tmp/gpg" --batch --import "$site/axis.gpg"
sudo gpg --homedir "$tmp/gpg" --with-colons --list-keys | awk -F: '$1=="fpr" {print $10 ":6:"}' |
    sudo gpg --homedir "$tmp/gpg" --import-ownertrust
cat > pacman.conf <<CONF
[options]
Architecture = auto
SigLevel = Required DatabaseRequired
[axis]
Server = file://$site/arch/\$arch
CONF
sudo pacman --config "$tmp/pacman.conf" --root "$tmp/arch" --dbpath "$tmp/db" --cachedir "$tmp/cache" --gpgdir "$tmp/gpg" --noconfirm -Sy --assume-installed iproute2 axis
arch/usr/bin/axis version

cp "$site/axis.rsa.pub" alpine/etc/apk/keys/
apk mkpkg -I name:iproute2 -I version:1.0-r0 -I arch:x86_64 -o ip.apk
sudo "$(command -v apk)" --root "$tmp/alpine" --initdb --allow-untrusted add --force-non-repository "$tmp/ip.apk"
sudo "$(command -v apk)" --root "$tmp/alpine" --no-cache -X "$site/alpine" add axis
alpine/usr/bin/axis version
