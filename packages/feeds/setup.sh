#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Configure the preview repository only. Installation is a separate choice.
set -eu
[ "$(id -u)" = 0 ] || { echo 'Run as root.' >&2; exit 1; }
base=@BASE@
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
umask 022
get_key() {
    wget -qO "$tmp/key" "$base/$1"
    echo "$2  $tmp/key" | sha256sum -c -
    mkdir -p "${3%/*}"
    cp "$tmp/key" "$3"
    chmod 644 "$3"
}
unsupported() {
    echo 'Unsupported Xtrim package architecture or distribution.' >&2
    exit 1
}
linux_arch() {
    case "$(uname -m)" in x86_64|aarch64) ;; *) unsupported ;; esac
}
if [ -f /etc/openwrt_release ]; then
    if command -v opkg >/dev/null; then
        arch=$(opkg print-architecture | awk '$2 ~ /^(x86_64|aarch64_cortex-a53)$/ {print $2; exit}')
        [ -n "$arch" ] || unsupported
        get_key xtrim.pub @OPKG@ /etc/opkg/keys/@KEYID@
        echo "src/gz xtrim $base/opkg/$arch" > /etc/opkg/xtrim.conf
        opkg update
    elif command -v apk >/dev/null; then
        arch=$(awk '/^(x86_64|aarch64_cortex-a53)$/ {print; exit}' /etc/apk/arch)
        [ -n "$arch" ] || unsupported
        get_key keys/xtrim.pem @APK@ /etc/apk/keys/xtrim.pem
        mkdir -p /etc/apk/repositories.d
        echo "$base/apk/$arch/packages.adb" > /etc/apk/repositories.d/xtrim.list
        apk update
    else
        unsupported
    fi
elif [ -f /etc/alpine-release ]; then
    linux_arch
    get_key xtrim.rsa.pub @APK@ /etc/apk/keys/xtrim.rsa.pub
    grep -qxF "$base/alpine" /etc/apk/repositories || printf '\n%s\n' "$base/alpine" >> /etc/apk/repositories
    apk update
elif [ -f /etc/arch-release ] && command -v pacman >/dev/null; then
    linux_arch
    get_key xtrim.gpg @APT@ /etc/pacman.d/xtrim.gpg
    pacman-key --add /etc/pacman.d/xtrim.gpg
    pacman-key --lsign-key @FPR@
    cat > /etc/pacman.d/xtrim.conf <<'ARCH'
[xtrim]
SigLevel = Required DatabaseRequired
Server = @BASE@/arch/$arch
ARCH
    grep -qxF 'Include = /etc/pacman.d/xtrim.conf' /etc/pacman.conf ||
        printf '\nInclude = /etc/pacman.d/xtrim.conf\n' >> /etc/pacman.conf
    echo 'Run pacman -Syu xtrim to refresh and install.'
elif [ ! -f /etc/debian_version ] && { command -v dnf >/dev/null || command -v yum >/dev/null; }; then
    linux_arch
    get_key xtrim.asc @ASC@ /etc/pki/rpm-gpg/Xtrim
    rpm --import /etc/pki/rpm-gpg/Xtrim
    mkdir -p /etc/yum.repos.d
    cat > /etc/yum.repos.d/xtrim.repo <<'REPO'
@REPO@
REPO
    manager=dnf
    command -v dnf >/dev/null || manager=yum
    "$manager" -y --disablerepo='*' --enablerepo=xtrim-preview makecache
elif command -v apt-get >/dev/null; then
    case "$(dpkg --print-architecture)" in amd64|arm64) ;; *) unsupported ;; esac
    get_key xtrim.gpg @APT@ /etc/apt/keyrings/xtrim.gpg
    file=/etc/apt/sources.list.d/xtrim.sources
    cat > "$file" <<'SOURCES'
@SOURCES@
SOURCES
    apt-get -o Dir::Etc::sourcelist="$file" -o Dir::Etc::sourceparts=- -o APT::Update::Error-Mode=any update
else
    unsupported
fi
