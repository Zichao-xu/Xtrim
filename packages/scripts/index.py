# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Signed repository metadata for each package manager. Used by feeds.py."""

import base64
import email.utils
import gzip
import hashlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import zlib

BASE = os.getenv("XTRIM_FEED_URL", "").rstrip("/")
KEY = Path(os.getenv("XTRIM_SIGNING_DIR", "/nonexistent"))
FEEDS = Path(__file__).resolve().parents[1] / "feeds"
ARCH = {"amd64": "x86_64", "arm64": "aarch64"}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def fingerprint():
    """The signing key is the one whose public half is in the repository."""
    out = subprocess.check_output(["gpg", "--homedir", KEY / "gnupg", "--with-colons", "--show-keys", FEEDS / "xtrim.asc"], text=True)
    return next(line.split(":")[9] for line in out.splitlines() if line.startswith("fpr:"))


def sign(file, out, mode="--detach-sign"):
    subprocess.run(
        [
            "gpg",
            "--homedir",
            KEY / "gnupg",
            "--local-user",
            fingerprint(),
            "--batch",
            "--yes",
            "--armor"
            if out.suffix == ".asc" or mode == "--clearsign"
            else "--no-armor",
            "--output",
            out,
            mode,
            file,
        ],
        check=True,
    )


def apt(source, site):
    root = site / "apt"
    pool = root / "pool"
    pool.mkdir(parents=True, exist_ok=True)
    suite = root / "dists/preview"
    sums = []
    for cpu in ARCH:
        folder = suite / f"main/binary-{cpu}"
        folder.mkdir(parents=True, exist_ok=True)
        index = ""
        for p in sorted(source.glob(f"*_{cpu}.deb")):
            shutil.copyfile(p, pool / p.name)
            index += (
                subprocess.check_output(["dpkg-deb", "-f", p], text=True).rstrip()
                + "\n"
            )
            index += f"Filename: pool/{p.name}\nSize: {p.stat().st_size}\nSHA256: {sha(p)}\n\n"
        (folder / "Packages").write_text(index)
        (folder / "Packages.gz").write_bytes(gzip.compress(index.encode(), mtime=0))
        for p in sorted(folder.glob("Packages*")):
            sums.append(f" {sha(p)} {p.stat().st_size} {p.relative_to(suite)}")
    release = suite / "Release"
    release.write_text(
        f"""Origin: Xtrim
Label: Xtrim
Suite: preview
Codename: preview
Date: {email.utils.formatdate(usegmt=True)}
Architectures: amd64 arm64
Components: main
SHA256:
"""
        + "\n".join(sums)
        + "\n"
    )
    sign(release, suite / "InRelease", "--clearsign")
    sign(release, suite / "Release.gpg")
    (site / "xtrim.sources").write_text(f"""Types: deb
URIs: {BASE}/apt
Suites: preview
Components: main
Architectures: amd64 arm64
Signed-By: /etc/apt/keyrings/xtrim.gpg
""")


def add(tf, name, data):
    obj = tarfile.TarInfo(name)
    obj.size = len(data)
    tf.addfile(obj, io.BytesIO(data))


def archlinux(arch, source, site):
    repo = site / "arch" / arch
    repo.mkdir(parents=True, exist_ok=True)
    db = repo / "xtrim.db"
    with tarfile.open(db, "w:gz") as tf:
        for p in sorted(source.glob(f"*-{arch}.pkg.tar.zst")):
            shutil.copyfile(p, repo / p.name)
            sig = repo / (p.name + ".sig")
            sign(p, sig)
            fields = {}
            for line in subprocess.check_output(
                ["tar", "-xOf", p, ".PKGINFO"], text=True
            ).splitlines():
                if " = " in line:
                    key, val = line.split(" = ", 1)
                    fields.setdefault(key, []).append(val)
            name = fields["pkgname"][0]
            version = fields["pkgver"][0]
            desc = {
                "FILENAME": p.name,
                "NAME": name,
                "BASE": name,
                "VERSION": version,
                "DESC": fields["pkgdesc"][0],
                "ARCH": arch,
                "CSIZE": p.stat().st_size,
                "ISIZE": fields["size"][0],
                "SHA256SUM": sha(p),
                "PGPSIG": base64.b64encode(sig.read_bytes()).decode(),
            }
            if "depend" in fields:
                desc["DEPENDS"] = "\n".join(fields["depend"])
            add(
                tf,
                name + "-" + version + "/desc",
                "".join(f"%{k}%\n{v}\n\n" for k, v in desc.items()).encode(),
            )
    sign(db, repo / "xtrim.db.sig")


def sign_apk(path, control_only=False):
    payload = path.read_bytes()
    size = len(payload)
    if control_only:
        # APK v2 signs the compressed control member, which includes the data hash.
        stream = zlib.decompressobj(31)
        stream.decompress(payload)
        if not stream.eof or not stream.unused_data:
            raise ValueError(path)
        size -= len(stream.unused_data)
    signature = subprocess.check_output(
        ["openssl", "dgst", "-sha256", "-sign", KEY / "apk.key"], input=payload[:size]
    )
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as t:
        add(t, ".SIGN.RSA256.xtrim.rsa.pub", signature)
        cutoff = t.offset
    path.write_bytes(gzip.compress(buf.getvalue()[:cutoff], mtime=0) + payload)


def alpine(arch, source, site):
    repo = site / "alpine" / arch
    repo.mkdir(parents=True, exist_ok=True)
    keys = repo / "keys"
    keys.mkdir()
    shutil.copyfile(site / "xtrim.rsa.pub", keys / "xtrim.rsa.pub")
    apk = ["apk", "--keys-dir", keys.resolve()]
    packages = []
    for p in source.glob(f"*_{arch}.apk"):
        dest = repo / (p.name.removesuffix(f"_{arch}.apk").replace("_", "-") + ".apk")
        shutil.copyfile(p, dest)
        sign_apk(dest, control_only=True)
        subprocess.run([*apk, "verify", dest], check=True)
        packages.append(dest.name)
    index = repo / "APKINDEX.tar.gz"
    subprocess.run([*apk, "index", "-o", index.name, *packages], cwd=repo, check=True)
    sign_apk(index)
    subprocess.run([*apk, "verify", index], check=True)
    shutil.rmtree(keys)


def rpm(source, site):
    repo = site / "rpm"
    repo.mkdir(exist_ok=True)
    for p in source.glob("*.rpm"):
        dest = repo / p.name
        shutil.copyfile(p, dest)
        subprocess.run(["rpmsign", "--define", "__gpg /usr/bin/gpg",
                        "--define", "_gpg_name " + fingerprint(),
                        "--define", "_gpg_path " + str(KEY / "gnupg"),
                        "--addsign", dest], check=True,
                       env=dict(os.environ, GNUPGHOME=str(KEY / "gnupg")))
    subprocess.run(["createrepo_c", repo], check=True)
    sign(repo / "repodata/repomd.xml", repo / "repodata/repomd.xml.asc")
    (site / "xtrim.repo").write_text(f"""[xtrim-preview]
name=Xtrim preview
baseurl={BASE}/rpm/
enabled=1
gpgcheck=1
repo_gpgcheck=1
gpgkey={BASE}/xtrim.asc
""")

