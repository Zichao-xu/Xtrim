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
import tarfile
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
NAME = "axis"
ARCH = {"arm64": ("aarch64_cortex-a53", 183), "amd64": ("x86_64", 62)}
DEPS = {"deb": "iproute2", "rpm": "iproute", "archlinux": "iproute2",
        "apk": "iproute2", "ipk": "ip-full"}
NOTICES = ["AXIS", "BoringSSL", "OpenSSL", "mldsa-native", "mlkem-native", "musl"]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def checked(path, manifest):
    data = path.read_bytes()
    rows = [line.split() for line in manifest.read_text().splitlines()]
    if [r for r in rows if r and r[-1] == path.name] != [[digest(data), path.name]]:
        raise ValueError(f"Missing or mismatched checksum for {path.name}")
    return data


def stage(folder, cpu, tree, manifest):
    data = checked(folder / f"axis-mesh-linux-{cpu}.tar.gz", manifest)
    doc = tree / "usr/share/doc/axis-mesh"
    binary = tree / "usr/lib/axis-mesh/axis-mesh"
    files = {"axis-mesh": binary, "README.md": doc / "README.md",
             "source/NOTICE": doc / "NOTICE"}
    for name in NOTICES:
        files["notices/" + name] = doc / "notices" / name
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as archive:
        # Historical archives predate the optional gateway and ICE libraries.
        if "axis-mesh/source/deps.sh" in archive.getnames():
            for name in ("libjuice", "miniupnpc"):
                files["notices/" + name] = doc / "notices" / name
        for name, dest in files.items():
            member = archive.getmember("axis-mesh/" + name)
            if not member.isfile() or not member.size:
                raise ValueError(name)
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(archive.extractfile(member).read())
            dest.chmod(0o755 if dest == binary else 0o644)
    elf = binary.read_bytes()
    if elf[:6] != b"\x7fELF\x02\x01" or int.from_bytes(elf[18:20], "little") != ARCH[cpu][1]:
        raise ValueError(f"Wrong target for {cpu}")
    binary.with_name("axis-tun").symlink_to("axis-mesh")
    (tree / "usr/bin").mkdir()
    (tree / "usr/bin/axis-mesh").symlink_to("../lib/axis-mesh/axis-mesh")


def add_client(folder, cpu, tree):
    name = f"axis-linux-{cpu}"
    data = checked(folder / (name + ".zip"), folder / "SHA256SUMS")
    private = tree / "usr/lib/axis"
    private.mkdir()
    doc = tree / "usr/share/doc/axis"
    doc.mkdir()
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        mesh = (tree / "usr/lib/axis-mesh/axis-mesh").read_bytes()
        if z.read(name + "/lib/axis-mesh/axis-mesh") != mesh:
            raise ValueError(f"Mismatched Mesh and terminal builds for {cpu}")
        for tool in ("axis", "axis-tun"):
            binary = z.read(name + "/" + tool)
            if binary[:6] != mesh[:6] or binary[18:20] != mesh[18:20]:
                raise ValueError(f"Wrong target for {tool} on {cpu}")
            (private / tool).write_bytes(binary)
            (private / tool).chmod(0o755)
        if name + "/LICENSE-DERP" in z.namelist():
            (doc / "LICENSE-DERP").write_bytes(z.read(name + "/LICENSE-DERP"))
        for file in ("LICENSE", "LICENSE-mldsa-native", "TERMINAL.md", "axis.conf.example"):
            (doc / file).write_bytes(z.read(name + "/" + file))
    (private / "axis-mesh").symlink_to("../axis-mesh/axis-mesh")
    (tree / "usr/bin/axis").symlink_to("../lib/axis/axis")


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
               maintainer="AXIS Packages <86253726+Zichao-xu@users.noreply.github.com>",
               description="AXIS Mesh for OpenWrt" if router else "AXIS terminal client and Mesh", license="MIT",
               contents=contents, section="net", priority="optional", ipk=dict(arch=arch))
    if router:
        cfg["scripts"] = dict(postinstall=str(ROOT / "openwrt/postinst"))
    if keys:
        cfg["rpm"] = dict(signature=dict(key_file=str(keys / "rpm.asc")))
        cfg["apk"] = dict(signature=dict(key_file=str(keys / "axis.rsa"), key_name="axis.rsa.pub"))
    config = tree.parent / "config.json"
    dest = out / "openwrt" if router else out
    dest.mkdir(exist_ok=True)
    for fmt, dep in DEPS.items():
        if (fmt == "ipk") != router:
            continue
        config.write_text(json.dumps(dict(cfg, depends=[dep])))
        subprocess.run([os.getenv("NFPM", "nfpm"), "package", "-p", fmt,
                        "-f", config, "-t", str(dest) + "/"], check=True)
    if not router:
        return
    target = dest / f"{NAME}-{version}-r1_{arch}.apk"
    info = dict(name=NAME, version=version+"-r1", arch=arch, description=cfg["description"],
                license="MIT", origin=NAME, depends=DEPS["ipk"])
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
    parser.add_argument("mesh", type=Path)
    parser.add_argument("--axis", type=Path, help="Linux ZIP directory (defaults to mesh directory)")
    parser.add_argument("--tag", default=(ROOT / "VERSION").read_text().strip())
    parser.add_argument("--manifest", type=Path, help="Approved Mesh checksums for offline signing")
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
    if args.keys and not args.manifest:
        parser.error("Provide an independently approved Mesh manifest for signing")
    if args.out.exists():
        parser.error("Choose a fresh output directory")
    args.out.parent.mkdir(parents=True, exist_ok=True)
    os.umask(0o022)
    with tempfile.TemporaryDirectory(dir=args.out.parent) as tmp:
        out = Path(tmp) / "packages"
        out.mkdir()
        for cpu in ARCH:
            tree = Path(tmp) / cpu
            stage(args.mesh, cpu, tree, args.manifest or args.mesh / "SHA256SUMS")
            router = Path(tmp) / (cpu + "-router")
            shutil.copytree(tree, router, symlinks=True)
            for script, path in (("axis", "usr/bin/axis"), ("axis.init", "etc/init.d/axis-mesh"),
                                 ("gateway", "usr/lib/axis-mesh/gateway")):
                dest = router / path
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / "openwrt" / script, dest)
                dest.chmod(0o755)
            package(cpu, router, out, args.keys, version, router=True)
            add_client(args.axis or args.mesh, cpu, tree)
            package(cpu, tree, out, args.keys, version)
        sums = [f"{digest(p.read_bytes())}  {p.relative_to(out)}\n"
                for p in sorted(out.rglob("*")) if p.is_file()]
        if len(sums) != 12:
            raise ValueError("Incomplete package set")
        (out / "SHA256SUMS").write_text("".join(sums))
        out.rename(args.out)


if __name__ == "__main__":
    main()
