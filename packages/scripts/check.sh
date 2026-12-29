#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Inspect the actual archives, not the staging tree.
set -euo pipefail
bundles=$(cd "${1:?Directory with the Linux ZIPs}" && pwd)
(cd "$bundles"; sha256sum -c SHA256SUMS)
cd "${2:?output directory}"
sha256sum -c SHA256SUMS
tmp=$(mktemp -d)
trap 'rm -r "$tmp"' EXIT
tar=${BSDTAR:-bsdtar}
for cpu in amd64 arm64; do
    arch=x86_64; router=x86_64
    if [[ $cpu == arm64 ]]; then arch=aarch64; router=aarch64_cortex-a53; fi
    for f in *_"$cpu".deb *."$arch".rpm *_"$arch".apk *-"$arch".pkg.tar.zst openwrt/*_"$router".ipk openwrt/*_"$router".apk; do
        d=$(mktemp -d "$tmp/pack.XXXXXX")
        case "$f" in
            *.deb) dpkg-deb -x "$f" "$d"; test -z "$(dpkg-deb -f "$f" Depends)" ;;
            *.ipk) "$tar" xOf "$f" ./data.tar.gz | "$tar" xf - -C "$d"
                "$tar" xOf "$f" ./control.tar.gz | "$tar" xOf - ./postinst | grep -F "xtrim running"
                ! "$tar" xOf "$f" ./control.tar.gz | "$tar" xOf - ./control | grep -q '^Depends:' ;;
            openwrt/*.apk)
                apk=${APK:-apk}
                # A disposable root tests the install layout without network access or dependencies.
                "$apk" --no-network --root "$d" --arch "$router" --initdb --allow-untrusted add --force-non-repository "$f"
                "$apk" adbdump --allow-untrusted "$f" | grep -F "post-upgrade:"
                ! "$apk" adbdump --allow-untrusted "$f" | grep -q '^  depends:' ;;
            *.rpm) "$tar" xf "$f" -C "$d"; ! strings "$f" | grep -qx iproute ;;
            *) "$tar" xf "$f" -C "$d"; ! grep -q '^depend = ' "$d/.PKGINFO" ;;
        esac
        if [[ $f == openwrt/* ]]; then
            for script in "$d/etc/init.d/xtrim" "$d/usr/lib/xtrim/gateway"; do
                test -x "$script"
                sh -n "$script"
            done
        fi
        test "$d/usr/bin/xtrim" -ef "$d/usr/lib/xtrim/xtrim"
        test -x "$d/usr/lib/xtrim/xtrim"
        for file in LICENSE LICENSING.md NOTICE notices/{GPL-2.0-only,Apache-2.0,Mesh,AXIS,argon2,libjuice,miniupnpc,musl,BoringSSL,OpenSSL,mlkem-native,mldsa-native}; do
            test -s "$d/usr/share/doc/xtrim/$file"
        done
        "$tar" xOf "$bundles/xtrim-linux-$cpu.zip" "xtrim-linux-$cpu/xtrim" | cmp - "$d/usr/lib/xtrim/xtrim"
        echo "$f OK"
    done
done
