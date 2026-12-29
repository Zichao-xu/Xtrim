# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Sourced in the disposable Linux build directory. Caller sets work.
# Use apk-tools 3 from a pinned Alpine filesystem, without changing the runner OS.
case $(uname -m) in
    x86_64) sha=56e2810205c17a5dff78cdd7b2c2af4ccdef16f18d765d5bb0f527438b136676 ;;
    aarch64) sha=3f1bd6811370264cc363bb991ff15ac67621b239ea6e25ff2eb22af3d0641473 ;;
    *) exit 2 ;;
esac
arch=$(uname -m)
curl --retry 3 -fsSL "https://dl-cdn.alpinelinux.org/alpine/v3.23/releases/$arch/alpine-minirootfs-3.23.8-$arch.tar.gz" -o "$work/alpine.tgz"
echo "$sha  $work/alpine.tgz" | sha256sum -c -
tar -xzf "$work/alpine.tgz" -C "$work" ./lib ./sbin/apk ./usr/lib
cat >"$work/bin/apk" <<SCRIPT
#!/bin/sh
exec "$work/lib/ld-musl-$arch.so.1" --library-path "$work/lib:$work/usr/lib" "$work/sbin/apk" "\$@"
SCRIPT
chmod +x "$work/bin/apk"
