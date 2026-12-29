#!/bin/bash
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Upgrade a real package under the real service manager: the running service must move to the new
# program, a stopped one must stay stopped, and the identity must survive.
# Disposable machine only, as root, with packages for its CPU.
# Usage: upgrade-lab.sh OLD NEW          deb, rpm or pkg.tar.zst on Debian or Ubuntu with systemd, rpm and pacman;
#                                        OLD and NEW may be the same file
#        upgrade-lab.sh OLD NEW ROOTFS   ipk or apk in an extracted OpenWrt rootfs, with its procd and package manager
set -euo pipefail
old=$(realpath "$1") new=$(realpath "$2") kind=${1##*.}
if [[ $kind == @(deb|rpm|zst) ]]; then
    [[ ! -e /usr/lib/xtrim && ! -e /var/lib/xtrim ]] || { echo "Xtrim is already installed here" >&2; exit 1; }
    db=$(mktemp -d)
    printf '[options]\nArchitecture = auto\nSigLevel = Never\n' >"$db/pacman.conf" # signed later, by the feeds
    # Not apt: its needrestart hook restarts outdated services by itself, which would hide a fault here.
    debian() { # wait while the system's own updates hold the lock
        for _ in $(seq 20); do
            dpkg "$@" >"$db/log" 2>&1 && return
            grep -q "lock was locked" "$db/log" || break
            sleep 3
        done
        return 1
    }
    clean() {
        systemctl disable -q --now xtrim.service || :
        [[ $kind != deb ]] || debian -P xtrim || cat "$db/log"
        rm -rf /etc/systemd/system/xtrim.service /var/lib/xtrim /usr/lib/xtrim /usr/bin/xtrim /usr/share/doc/xtrim "$db"
        systemctl daemon-reload
    }
    trap clean EXIT
    in_root() { sh -c "$*"; }
    add() {
        case $kind in
            deb) debian -i "$1" ;;
            rpm) rpm --dbpath "$db" -U --nodeps --force "$1" >"$db/log" 2>&1 ;;
            zst) # nfpm writes the install script for bash, which is /bin/sh on Arch
                unshare --mount sh -c 'mount --bind /bin/bash /bin/sh; exec pacman --config "$1/pacman.conf" --dbpath "$1" -U --noconfirm "$2"' \
                    sh "$db" "$1" >"$db/log" 2>&1 && ! grep "^error:" "$db/log" ;;
        esac || { cat "$db/log"; return 1; }
    }
    pid() { systemctl show -p MainPID --value xtrim.service; }
    service() { systemctl "$1" xtrim.service; }
    state=/var/lib/xtrim root=
elif [[ -z ${INNER:-} ]]; then
    INNER=1 exec unshare --mount --net --pid --fork --mount-proc bash "$0" "$@"
else
    root=$(realpath "$3") state=/etc/xtrim
    mount --bind "$root" "$root"
    mount -t proc proc "$root/proc"; mount --rbind /dev "$root/dev"; mount -t tmpfs tmpfs "$root/tmp"
    mkdir -p "$root/tmp/run/ubus" "$root/tmp/lock" "$root/tmp/lib/opkg"
    rm -rf "$root/etc/xtrim"
    ip link set lo up; ip link add wan0 type dummy; ip addr add 192.0.2.10/24 dev wan0; ip link set wan0 up
    ip route add default via 192.0.2.1
    in_root() { chroot "$root" /bin/sh -c "$*"; }
    in_root ubusd & sleep 1
    in_root procd & sleep 1
    add() {
        cp "$1" "$root/tmp/xtrim.$kind"
        if [[ $kind == ipk ]]; then
            in_root "opkg --add-arch all:1 --add-arch aarch64_cortex-a53:10 --add-arch x86_64:10 install --force-reinstall /tmp/xtrim.ipk"
        else
            in_root "echo aarch64_cortex-a53 >>/etc/apk/arch; apk add --no-network --allow-untrusted /tmp/xtrim.apk"
        fi >"$root/tmp/add.log" 2>&1 || { cat "$root/tmp/add.log"; return 1; }
    }
    pid() { in_root "ubus call service list '{\"name\":\"xtrim\"}' | jsonfilter -q -e '@.xtrim.instances.instance1.pid'" || echo 0; }
    service() { in_root "/etc/init.d/xtrim $1"; }
fi
sum() { sha256sum "$1" | cut -d' ' -f1; }
identity() { (cd "$root$state"; sha256sum node.pq network); }
running() { # wait for a service that still runs the same process two seconds later
    for _ in $(seq 15); do
        p=$(pid); sleep 2
        if [[ ${p:-0} != 0 && $p == "$(pid)" ]]; then echo "$p"; return; fi
    done
    echo "The service does not stay up" >&2; return 1
}
add "$old"
in_root "echo fixture-passphrase | xtrim create" >/dev/null
before=$(running) keys=$(identity)
[[ $(sum "/proc/$before/exe") == "$(sum "$root/usr/lib/xtrim/xtrim")" ]]
add "$new"
after=$(running)
[[ $after != "$before" ]] || { echo "FAIL $kind: process $before still runs the old program" >&2; exit 1; }
[[ $(sum "/proc/$after/exe") == "$(sum "$root/usr/lib/xtrim/xtrim")" ]]
[[ $keys == "$(identity)" ]]
service stop
until p=$(pid); [[ ${p:-0} == 0 ]]; do sleep 0.2; done # procd returns before the process has ended
add "$old"; add "$new"; sleep 3
p=$(pid); [[ ${p:-0} == 0 ]] || { echo "FAIL $kind: the upgrade started a stopped service" >&2; exit 1; }
echo "PASS $kind upgrade: running service replaced, stopped service left alone, identity kept"
