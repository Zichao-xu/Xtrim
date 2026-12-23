#!/usr/bin/env bash
# Inspect the actual archives, not the staging tree.
set -euo pipefail
mesh=$(cd "${1:?Mesh artifact directory}" && pwd)
(cd "$mesh"; sha256sum -c SHA256SUMS)
client=$(cd "${3:-$mesh}" && pwd)
cd "${2:?output directory}"
sha256sum -c SHA256SUMS
tmp=$(mktemp -d)
trap 'rm -r "$tmp"' EXIT
tar=${BSDTAR:-bsdtar}
for cpu in amd64 arm64; do
    arch=x86_64; router=x86_64
    if [[ $cpu == arm64 ]]; then arch=aarch64; router=aarch64_cortex-a53; fi
    "$tar" xOf "$mesh/axis-mesh-linux-$cpu.tar.gz" axis-mesh/axis-mesh > "$tmp/ref"
    for f in *_"$cpu".deb *."$arch".rpm *_"$arch".apk *-"$arch".pkg.tar.zst openwrt/*_"$router".ipk openwrt/*_"$router".apk; do
        d=$(mktemp -d "$tmp/pack.XXXXXX")
        case "$f" in
            *.deb) dpkg-deb -x "$f" "$d"; test -z "$(dpkg-deb -f "$f" Depends)" ;;
            *.ipk) "$tar" xOf "$f" ./data.tar.gz | "$tar" xf - -C "$d"
                "$tar" xOf "$f" ./control.tar.gz | "$tar" xOf - ./postinst | grep -F "axis-mesh running"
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
        cmp "$tmp/ref" "$d/usr/bin/axis-mesh"
        test "$d/usr/lib/axis-mesh/axis-tun" -ef "$d/usr/lib/axis/axis-tun"
        test -x "$d/usr/bin/axis-mesh"
        test -x "$d/usr/bin/axis"
        if [[ $f == openwrt/* ]]; then
            for script in "$d/etc/init.d/axis-mesh" "$d/usr/lib/axis-mesh/gateway"; do
                test -x "$script"
                sh -n "$script"
            done
        fi
        test "$d/usr/bin/axis" -ef "$d/usr/lib/axis/axis"
        test "$d/usr/lib/axis/axis-mesh" -ef "$d/usr/bin/axis-mesh"
        for tool in axis axis-tun; do
            test -x "$d/usr/lib/axis/$tool"
            "$tar" xOf "$client/axis-linux-$cpu.zip" "axis-linux-$cpu/$tool" | cmp - "$d/usr/lib/axis/$tool"
        done
        echo "$f OK"
    done
done
