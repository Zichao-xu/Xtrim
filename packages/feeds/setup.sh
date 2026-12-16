#!/bin/sh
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
    echo 'Unsupported AXIS package architecture or distribution.' >&2
    exit 1
}
if [ -f /etc/openwrt_release ]; then
    if command -v opkg >/dev/null; then
        arch=$(opkg print-architecture | awk '$2 ~ /^(x86_64|aarch64_cortex-a53)$/ {print $2; exit}')
        [ -n "$arch" ] || unsupported
        get_key axis.pub @OPKG@ /etc/opkg/keys/01f82a54a034f0af
        echo "src/gz axis $base/opkg/$arch" > /etc/opkg/axis.conf
        opkg update
    elif command -v apk >/dev/null; then
        arch=$(awk '/^(x86_64|aarch64_cortex-a53)$/ {print; exit}' /etc/apk/arch)
        [ -n "$arch" ] || unsupported
        get_key keys/axis.pem @APK@ /etc/apk/keys/axis.pem
        mkdir -p /etc/apk/repositories.d
        echo "$base/apk/$arch/packages.adb" > /etc/apk/repositories.d/axis.list
        apk update
    else
        unsupported
    fi
elif command -v apt-get >/dev/null; then
    case "$(dpkg --print-architecture)" in amd64|arm64) ;; *) unsupported ;; esac
    get_key axis.gpg @APT@ /etc/apt/keyrings/axis.gpg
    file=/etc/apt/sources.list.d/axis.sources
    cat > "$file" <<'SOURCES'
@SOURCES@
SOURCES
    apt-get -o Dir::Etc::sourcelist="$file" -o Dir::Etc::sourceparts=- -o APT::Update::Error-Mode=any update
else
    unsupported
fi
