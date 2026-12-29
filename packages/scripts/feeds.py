# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Publish verified release artifacts as a single signed Linux and OpenWrt snapshot."""
import argparse
import gzip
import io
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile

from index import ARCH, BASE, FEEDS, KEY, alpine, apt, archlinux, fingerprint, rpm, sha


def run(*cmd, cwd=None):
    return subprocess.check_output(cmd, cwd=cwd)


def version(number):
    if not re.fullmatch(r"[1-9][0-9]*(?:[.][0-9]+){0,2}", number):
        raise ValueError("Expected a version such as 1 or 1.2")
    return number + ".0" * (2 - number.count("."))


def inputs(src, number):
    v = version(number)
    files = []
    for cpu, arch in (("arm64", "aarch64_cortex-a53"), ("amd64", "x86_64")):
        files.extend([f"xtrim_{v}-1_{cpu}.deb", f"openwrt-xtrim_{v}-1_{arch}.ipk",
                      f"openwrt-xtrim-{v}-r1_{arch}.apk"])
    for arch in ARCH.values():
        files.extend([f"xtrim-{v}-1.{arch}.rpm", f"xtrim-{v}-1-{arch}.pkg.tar.zst",
                      f"xtrim_{v}-r1_{arch}.apk"])
    manifest = src / "SHA256SUMS-linux"
    actual = {p.name for p in src.iterdir() if p != manifest}
    if actual != set(files):
        raise ValueError(f"Package coverage mismatch: {sorted(actual ^ set(files))}")
    rows = [line.split() for line in manifest.read_text().splitlines()]
    for name in files:
        if [r for r in rows if r and r[-1] == name] != [[sha(src / name), name]]:
            raise ValueError(f"Checksum mismatch for {name}")
    return files


def opkg(ipk, arch, site):
    dest = site / "opkg" / arch
    dest.mkdir(parents=True)
    package = dest / ipk.name.removeprefix("openwrt-")
    shutil.copyfile(ipk, package)
    with tarfile.open(ipk) as outer:
        control = outer.extractfile("./control.tar.gz").read()
    with tarfile.open(fileobj=io.BytesIO(control)) as inner:
        fields = inner.extractfile("./control").read().decode().strip()
    if "Package: xtrim" not in fields.splitlines() or f"Architecture: {arch}" not in fields.splitlines():
        raise ValueError(ipk.name)
    data = (f"{fields}\nFilename: {package.name}\nSize: {package.stat().st_size}\n"
            f"SHA256sum: {sha(package)}\n\n").encode()
    index = dest / "Packages"
    index.write_bytes(data)
    (dest / "Packages.gz").write_bytes(gzip.compress(data, mtime=0))
    run("usign", "-S", "-m", index, "-s", KEY / "opkg.key")
    run("usign", "-V", "-m", index, "-p", site / "xtrim.pub")


def apk(package, arch, site, v):
    dest = site / "apk" / arch
    dest.mkdir(parents=True)
    target = dest / f"xtrim-{v}-r1.apk"
    shutil.copyfile(package, target)
    run("apk", "adbsign", "--allow-untrusted", "--sign-key", KEY / "apk.key", target)
    keys = site / "keys"
    run("apk", "--keys-dir", keys, "verify", target)
    run("apk", "--keys-dir", keys, "mkndx", "--sign-key", KEY / "apk.key",
        "--output", "packages.adb", target.name, cwd=dest)
    run("apk", "--keys-dir", keys, "verify", dest / "packages.adb")


def build(src, site, number):
    names = inputs(src, number)
    if not BASE.startswith("https://") or not KEY.is_absolute():
        raise ValueError("Set XTRIM_FEED_URL and an absolute XTRIM_SIGNING_DIR")
    # Clients get the public keys of the repository. A signature by any other key fails below.
    (site / "keys").mkdir(parents=True)
    for source, name in (("xtrim.asc", "xtrim.asc"), ("xtrim.pub", "xtrim.pub"), ("xtrim.pem", "keys/xtrim.pem"), ("xtrim.pem", "xtrim.rsa.pub")):
        shutil.copyfile(FEEDS / source, site / name)
    run("gpg", "--homedir", KEY / "gnupg", "--output", site / "xtrim.gpg", "--dearmor", site / "xtrim.asc")
    with tempfile.TemporaryDirectory() as tmp:
        for name in names:
            if not name.startswith("openwrt-"):
                shutil.copyfile(src / name, Path(tmp) / name)
        apt(Path(tmp), site)
        rpm(Path(tmp), site)
        db = Path(tmp) / "rpmdb"
        run("rpmkeys", "--dbpath", db, "--import", site / "xtrim.asc")
        for package in (site / "rpm").glob("*.rpm"):
            result = run("rpmkeys", "--dbpath", db, "-Kv", package)
            if b"Signature" not in result or b"NOT OK" in result:
                raise ValueError(result)
        verify = ["gpgv", "--keyring", site / "xtrim.gpg"]
        run(*verify, site / "rpm/repodata/repomd.xml.asc", site / "rpm/repodata/repomd.xml")
        for arch in ARCH.values():
            archlinux(arch, Path(tmp), site)
            for sig in (site / "arch" / arch).glob("*.sig"):
                run(*verify, sig, sig.with_suffix(""))
            alpine(arch, Path(tmp), site)
    run("gpgv", "--keyring", site / "xtrim.gpg", site / "apt/dists/preview/InRelease")
    for i, arch in enumerate(("aarch64_cortex-a53", "x86_64")):
        opkg(src / names[3*i+1], arch, site)
        apk(src / names[3*i+2], arch, site, version(number))
    setup = (FEEDS / "setup.sh").read_text().replace("@BASE@", BASE)
    opkg_id = run("usign", "-F", "-p", site / "xtrim.pub").decode().strip()
    for token, key in (("ASC", "xtrim.asc"), ("APT", "xtrim.gpg"), ("APK", "keys/xtrim.pem"), ("OPKG", "xtrim.pub")):
        setup = setup.replace(f"@{token}@", sha(site / key))
    setup = setup.replace("@FPR@", fingerprint()).replace("@KEYID@", opkg_id).replace("@REPO@", (site / "xtrim.repo").read_text().strip().replace(BASE + "/xtrim.asc", "file:///etc/pki/rpm-gpg/Xtrim"))
    (site / "setup.sh").write_text(setup.replace("@SOURCES@", (site / "xtrim.sources").read_text().strip()))
    for page in ("index.html", "zh-CN.html"):
        html = (FEEDS / page).read_text()
        (site / page).write_text(html.replace("@VERSION@", number).replace("@BASE@", BASE))
    (site / "version.txt").write_text(number + "\n")
    (site / "SHA256SUMS").write_text("".join(
        f"{sha(f)}  {f.relative_to(site)}\n" for f in sorted(site.rglob("*")) if f.is_file()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    parser.add_argument("source", type=Path)
    parser.add_argument("site", type=Path)
    args = parser.parse_args()
    build(args.source.resolve(), args.site.resolve(), args.version)
