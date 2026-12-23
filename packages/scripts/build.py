"""Stage native packages from reviewed upstream artifacts. No source checkout required."""
import argparse
import hashlib
import io
import json
import os
import re
import shutil
from pathlib import Path
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
NAME = "xtrim"
ARCH = {"arm64": ("aarch64_cortex-a53", 183), "amd64": ("x86_64", 62)}
FORMATS = ["deb", "rpm", "archlinux", "apk", "ipk"]  # no runtime dependencies (D017)
NOTICES = ["AXIS", "BoringSSL", "OpenSSL", "mldsa-native", "mlkem-native", "musl", "libjuice", "miniupnpc"]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def checked(path, manifest):
    data = path.read_bytes()
    rows = [line.split() for line in manifest.read_text().splitlines()]
    if [r for r in rows if r and r[-1] == path.name] != [[digest(data), path.name]]:
        raise ValueError(f"Missing or mismatched checksum for {path.name}")
    return data


def stage(folder, cpu, tree):
    """The client bundle for one CPU, as /usr/lib/xtrim."""
    name = f"xtrim-linux-{cpu}"
    private, doc = tree / "usr/lib/xtrim", tree / "usr/share/doc/xtrim"
    (doc / "notices").mkdir(parents=True)
    private.mkdir(parents=True)
    with zipfile.ZipFile(io.BytesIO(checked(folder / (name + ".zip"), folder / "SHA256SUMS"))) as z:
        for tool in ("xtrim", "xtrim-mesh", "axis"):
            elf = z.read(f"{name}/{tool}")
            if elf[:6] != b"\x7fELF\x02\x01" or int.from_bytes(elf[18:20], "little") != ARCH[cpu][1]:
                raise ValueError(f"Wrong target for {tool} on {cpu}")
            (private / tool).write_bytes(elf)
            (private / tool).chmod(0o755)
        for file in ("LICENSE", "README.md", "MANAGED.md", "TERMINAL.md", "axis.conf.example", "source/NOTICE",
                     *("notices/" + n for n in NOTICES)):
            (doc / Path(file).name if file == "source/NOTICE" else doc / file).write_bytes(z.read(f"{name}/{file}"))
    (tree / "usr/bin").mkdir()
    (tree / "usr/bin/xtrim").symlink_to("../lib/xtrim/xtrim")


def package(cpu, tree, out, keys, version, router=False):
    contents = []
    for path in sorted(tree.rglob("*")):
        if path.is_dir():
            continue
        dst = "/" + str(path.relative_to(tree))
        if path.is_symlink():
            contents.append(dict(type="symlink", src=os.readlink(path), dst=dst))
        else:
            contents.append(dict(src=str(path), dst=dst, file_info=dict(mode=path.stat().st_mode & 0o777)))
    arch = ARCH[cpu][0]
    cfg = dict(name=NAME, arch=cpu, platform="linux", version=version, release="1",
               maintainer="Xtrim Packages <86253726+Zichao-xu@users.noreply.github.com>",
               description="Connects your devices over AXIS", license="MIT",
               contents=contents, section="net", priority="optional", ipk=dict(arch=arch))
    if router:
        cfg["scripts"] = dict(postinstall=str(ROOT / "openwrt/postinst"))
    if keys:
        cfg["rpm"] = dict(signature=dict(key_file=str(keys / "rpm.asc")))
        cfg["apk"] = dict(signature=dict(key_file=str(keys / "axis.rsa"), key_name="axis.rsa.pub"))
    config = tree.parent / "config.json"
    dest = out / "openwrt" if router else out
    dest.mkdir(exist_ok=True)
    config.write_text(json.dumps(cfg))
    for fmt in FORMATS:
        if (fmt == "ipk") != router:
            continue
        subprocess.run([os.getenv("NFPM", "nfpm"), "package", "-p", fmt,
                        "-f", config, "-t", str(dest) + "/"], check=True)
    if not router:
        return
    target = dest / f"{NAME}-{version}-r1_{arch}.apk"
    info = dict(name=NAME, version=version+"-r1", arch=arch, description=cfg["description"],
                license="MIT", origin=NAME)
    args = [arg for k, v in info.items() for arg in ("--info", f"{k}:{v}")]
    apk = os.getenv("APK", "apk")
    subprocess.run([apk, "mkpkg", "--compat", "3.0.0", "--files", tree,
                    "--script", f"post-upgrade:{ROOT / 'openwrt/postinst'}",
                    "--output", target, *args], check=True)
    if keys:
        subprocess.run([apk, "adbsign", "--allow-untrusted", "--sign-key",
                        keys / "axis.rsa", target], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundles", type=Path, help="Directory with the Linux ZIPs and their SHA256SUMS")
    parser.add_argument("--tag", default=(ROOT / "VERSION").read_text().strip())
    parser.add_argument("--keys", type=Path, help="Explicit offline signing directory")
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    if not re.fullmatch(r"v?[0-9]+(?:[.][0-9]+){0,2}", args.tag):
        parser.error("Expected vN, vN.N or vN.N.N")
    version = args.tag.removeprefix("v")
    version += ".0" * (2 - version.count("."))
    args.out = args.out or ROOT / "dist" / version
    if os.geteuid() != 0:
        parser.error("Use a disposable Linux builder as root for APK file ownership")
    if args.out.exists():
        parser.error("Choose a fresh output directory")
    args.out.parent.mkdir(parents=True, exist_ok=True)
    os.umask(0o022)
    with tempfile.TemporaryDirectory(dir=args.out.parent) as tmp:
        out = Path(tmp) / "packages"
        out.mkdir()
        for cpu in ARCH:
            tree = Path(tmp) / cpu
            stage(args.bundles, cpu, tree)
            router = Path(tmp) / (cpu + "-router")
            shutil.copytree(tree, router, symlinks=True)
            for script, path in (("xtrim.init", "etc/init.d/xtrim"),
                                 ("gateway", "usr/lib/xtrim/gateway")):
                dest = router / path
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / "openwrt" / script, dest)
                dest.chmod(0o755)
            package(cpu, router, out, args.keys, version, router=True)
            package(cpu, tree, out, args.keys, version)
        sums = [f"{digest(p.read_bytes())}  {p.relative_to(out)}\n"
                for p in sorted(out.rglob("*")) if p.is_file()]
        if len(sums) != 12:
            raise ValueError("Incomplete package set")
        (out / "SHA256SUMS").write_text("".join(sums))
        out.rename(args.out)


if __name__ == "__main__":
    main()
