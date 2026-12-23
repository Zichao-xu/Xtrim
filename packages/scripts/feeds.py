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

from index import ARCH, BASE, KEY, alpine, apt, archlinux, rpm, sha


def run(*cmd, cwd=None):
    return subprocess.check_output(cmd, cwd=cwd)


def version(tag):
    if not re.fullmatch(r"v[0-9]+(?:[.][0-9]+){0,2}", tag):
        raise ValueError("Expected a numeric AXIS tag")
    return tag[1:] + ".0" * (2 - tag.count("."))


def inputs(src, tag):
    v = version(tag)
    files = []
    for cpu, arch in (("arm64", "aarch64_cortex-a53"), ("amd64", "x86_64")):
        files.extend([f"axis_{v}-1_{cpu}.deb", f"openwrt-axis_{v}-1_{arch}.ipk",
                      f"openwrt-axis-{v}-r1_{arch}.apk"])
    for arch in ARCH.values():
        files.extend([f"axis-{v}-1.{arch}.rpm", f"axis-{v}-1-{arch}.pkg.tar.zst",
                      f"axis_{v}-r1_{arch}.apk"])
    manifest = src / ("SHA256SUMS-linux" if (src / "SHA256SUMS-linux").exists() else "SHA256SUMS")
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
    if "Package: axis" not in fields.splitlines() or f"Architecture: {arch}" not in fields.splitlines():
        raise ValueError(ipk.name)
    data = (f"{fields}\nFilename: {package.name}\nSize: {package.stat().st_size}\n"
            f"SHA256sum: {sha(package)}\n\n").encode()
    index = dest / "Packages"
    index.write_bytes(data)
    (dest / "Packages.gz").write_bytes(gzip.compress(data, mtime=0))
    run("usign", "-S", "-m", index, "-s", KEY / "opkg.key")
    run("usign", "-V", "-m", index, "-p", site / "axis.pub")


def apk(package, arch, site, v):
    dest = site / "apk" / arch
    dest.mkdir(parents=True)
    target = dest / f"axis-{v}-r1.apk"
    shutil.copyfile(package, target)
    run("apk", "adbsign", "--allow-untrusted", "--sign-key", KEY / "axis.rsa", target)
    keys = site / "keys"
    run("apk", "--keys-dir", keys, "verify", target)
    run("apk", "--keys-dir", keys, "mkndx", "--sign-key", KEY / "axis.rsa",
        "--output", "packages.adb", target.name, cwd=dest)
    run("apk", "--keys-dir", keys, "verify", dest / "packages.adb")


def build(src, site, tag):
    names = inputs(src, tag)
    if not BASE.startswith("https://") or not KEY.is_absolute():
        raise ValueError("Set AXIS_FEED_URL and an absolute AXIS_SIGNING_DIR")
    fpr = os.environ["AXIS_APT_FINGERPRINT"]
    site.mkdir()
    (site / "keys").mkdir()
    (site / "axis.gpg").write_bytes(run("gpg", "--homedir", KEY / "gnupg", "--export", fpr))
    shutil.copyfile(KEY / "opkg.pub", site / "axis.pub")
    run("openssl", "rsa", "-in", KEY / "axis.rsa", "-pubout", "-out", site / "keys/axis.pem")
    shutil.copyfile(site / "keys/axis.pem", site / "axis.rsa.pub")
    (site / "axis.asc").write_bytes(run("gpg", "--homedir", KEY / "gnupg", "--armor", "--export", fpr))
    with tempfile.TemporaryDirectory() as tmp:
        for name in names:
            if not name.startswith("openwrt-"):
                shutil.copyfile(src / name, Path(tmp) / name)
        apt(Path(tmp), site)
        rpm(Path(tmp), site, unsigned=True)
        db = Path(tmp) / "rpmdb"
        run("rpmkeys", "--dbpath", db, "--import", site / "axis.asc")
        for package in (site / "rpm").glob("*.rpm"):
            result = run("rpmkeys", "--dbpath", db, "-Kv", package)
            if b"Signature" not in result or b"NOT OK" in result:
                raise ValueError(result)
        verify = ["gpgv", "--keyring", site / "axis.gpg"]
        run(*verify, site / "rpm/repodata/repomd.xml.asc", site / "rpm/repodata/repomd.xml")
        for arch in ARCH.values():
            archlinux(arch, Path(tmp), site)
            for sig in (site / "arch" / arch).glob("*.sig"):
                run(*verify, sig, sig.with_suffix(""))
            alpine(arch, Path(tmp), site, unsigned=True)
    run("gpgv", "--keyring", site / "axis.gpg", site / "apt/dists/preview/InRelease")
    for i, arch in enumerate(("aarch64_cortex-a53", "x86_64")):
        opkg(src / names[3*i+1], arch, site)
        apk(src / names[3*i+2], arch, site, version(tag))
    templates = Path(__file__).resolve().parents[1] / "feeds"
    setup = (templates / "setup.sh").read_text().replace("@BASE@", BASE)
    for token, key in (("ASC", "axis.asc"), ("APT", "axis.gpg"), ("APK", "keys/axis.pem"), ("OPKG", "axis.pub")):
        setup = setup.replace(f"@{token}@", sha(site / key))
    setup = setup.replace("@FPR@", fpr).replace("@REPO@", (site / "axis.repo").read_text().strip().replace(BASE + "/axis.asc", "file:///etc/pki/rpm-gpg/AXIS"))
    (site / "setup.sh").write_text(setup.replace("@SOURCES@", (site / "axis.sources").read_text().strip()))
    shutil.copyfile(templates.parents[1] / "docs/brand/axis-dark.png", site / "logo.png")
    html = (templates / "index.html").read_text()
    (site / "index.html").write_text(html.replace("@TAG@", tag).replace("@BASE@", BASE))
    (site / "version.txt").write_text(tag + "\n")
    (site / "SHA256SUMS").write_text("".join(
        f"{sha(f)}  {f.relative_to(site)}\n" for f in sorted(site.rglob("*")) if f.is_file()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tag")
    parser.add_argument("source", type=Path)
    parser.add_argument("site", type=Path)
    args = parser.parse_args()
    build(args.source.resolve(), args.site.resolve(), args.tag)
