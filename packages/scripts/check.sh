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
            *.deb) dpkg-deb -x "$f" "$d"; dep=$(dpkg-deb -f "$f" Depends); test "$dep" = iproute2 ;;
            *.ipk) "$tar" xOf "$f" ./data.tar.gz | "$tar" xf - -C "$d"
                "$tar" xOf "$f" ./control.tar.gz | "$tar" xOf - ./postinst | grep -F "axis-mesh running"
                "$tar" xOf "$f" ./control.tar.gz | "$tar" xOf - ./control | grep -x 'Depends: ip-full' ;;
            openwrt/*.apk)
                apk=${APK:-apk}
                # A disposable dependency stub tests the install layout without network access.
                "$apk" mkpkg --compat 3.0.0 -I name:ip-full -I version:1.0-r0 -I arch:"$router" -o "$d/ip.apk"
                "$apk" --no-network --root "$d" --arch "$router" --initdb --allow-untrusted add --force-non-repository "$d/ip.apk" "$f"
                "$apk" adbdump --allow-untrusted "$f" | grep -F "post-upgrade:"
                "$apk" adbdump --allow-untrusted "$f" | grep -x '    - ip-full' ;;
            *.rpm) "$tar" xf "$f" -C "$d"; strings "$f" | grep -x iproute ;;
            *) "$tar" xf "$f" -C "$d"; grep -x 'depend = iproute2' "$d/.PKGINFO" ;;
        esac
        cmp "$tmp/ref" "$d/usr/bin/axis-mesh"
        test "$d/usr/lib/axis-mesh/axis-tun" -ef "$d/usr/bin/axis-mesh"
        test -x "$d/usr/bin/axis-mesh"
        test -x "$d/usr/bin/axis"
        if [[ $f == openwrt/* ]]; then
            test ! -e "$d/usr/lib/axis"
            for script in "$d/etc/init.d/axis-mesh" "$d/usr/lib/axis-mesh/gateway" "$d/usr/bin/axis"; do
                test -x "$script"
                sh -n "$script"
            done
            grep -Fq 'exec /usr/lib/axis-mesh/axis-mesh' "$d/usr/bin/axis"
        else
            test "$d/usr/bin/axis" -ef "$d/usr/lib/axis/axis"
            test "$d/usr/lib/axis/axis-mesh" -ef "$d/usr/bin/axis-mesh"
            for tool in axis axis-tun; do
                test -x "$d/usr/lib/axis/$tool"
                "$tar" xOf "$client/axis-linux-$cpu.zip" "axis-linux-$cpu/$tool" | cmp - "$d/usr/lib/axis/$tool"
            done
        fi
        echo "$f OK"
    done
done
