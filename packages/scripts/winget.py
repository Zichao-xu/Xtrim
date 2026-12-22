"""Stage a WinGet submission from a published AXIS release, or submit it once."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile
import zipfile

SOURCE = "Zichao-xu/AXIS"
UPSTREAM = "microsoft/winget-pkgs"
FORK = "Zichao-xu/winget-pkgs"
PACKAGE = "Zichao-xu.AXIS"
ROOT = "manifests/z/Zichao-xu/AXIS"
SCHEMA = "1.10.0"


def api(repo, path, **body):
    cmd = ["gh", "api", f"repos/{repo}/{path}"]
    if body:
        cmd += ["--input", "-"]
    return json.loads(subprocess.check_output(cmd, input=json.dumps(body) if body else None, text=True))


def stage(tag, source, dest):
    version = tag.removeprefix("v")
    if not re.fullmatch(r"v[0-9]+(?:\.[0-9]+){0,2}", tag):
        raise ValueError("Expected a numeric AXIS tag")
    base = f"https://github.com/{SOURCE}"
    installers = []
    for cpu, arch in (("amd64", "x64"), ("arm64", "arm64")):
        folder = f"axis-windows-{cpu}"
        name = folder + ".zip"
        digest = hashlib.sha256((source / name).read_bytes()).hexdigest()
        sums = (source / "SHA256SUMS").read_text().splitlines()
        if [s.split() for s in sums if s.endswith(" " + name)] != [[digest, name]]:
            raise ValueError(f"Invalid checksum for {name}")
        with zipfile.ZipFile(source / name) as bundle:
            for file in ("axis.exe", "axis-mesh.exe", "axis-tun.exe", "wintun.dll"):
                if not bundle.getinfo(f"{folder}/{file}").file_size:
                    raise ValueError(file)
        installers.append(f"""- Architecture: {arch}
  NestedInstallerFiles:
  - RelativeFilePath: {folder}\\axis.exe
    PortableCommandAlias: axis
  InstallerUrl: {base}/releases/download/{tag}/{name}
  InstallerSha256: {digest.upper()}""")
    files = {
        "version": ("", "DefaultLocale: en-US"),
        "defaultLocale": (".locale.en-US", f"""PackageLocale: en-US
Publisher: Zichao-xu
PublisherUrl: https://github.com/Zichao-xu
PublisherSupportUrl: {base}/issues
PrivacyUrl: {base}/blob/main/PRIVACY.md
PackageName: AXIS
PackageUrl: {base}
License: MIT
LicenseUrl: {base}/blob/{tag}/LICENSE
ShortDescription: Command-line client for encrypted tunnels and private mesh networks (preview).
Description: >-
  WinGet registers axis.exe and extracts axis-mesh.exe, axis-tun.exe,
  wintun.dll and the test-signed driver package (axis.sys, axis.inf, axis.cat).
  It does not run install.ps1 or uninstall.ps1 or install the driver.
Moniker: axis
ReleaseNotesUrl: {base}/releases/tag/{tag}"""),
        "installer": (".installer", """InstallerType: zip
NestedInstallerType: portable
ArchiveBinariesDependOnPath: true
Commands:
- axis
Installers:
""" + "\n".join(installers)),
    }
    dest.mkdir(parents=True, exist_ok=True)
    for kind, (suffix, fields) in files.items():
        (dest / f"{PACKAGE}{suffix}.yaml").write_text(f"""# yaml-language-server: $schema=https://aka.ms/winget-manifest.{kind}.{SCHEMA}.schema.json

PackageIdentifier: {PACKAGE}
PackageVersion: '{version}'
{fields}
ManifestType: {kind}
ManifestVersion: {SCHEMA}
""", encoding="utf-8", newline="\n")


def submit(tag, folder):
    version = tag[1:]
    branch = f"codex/axis-{tag}"
    head = FORK.split("/")[0] + ":" + branch
    existing = api(UPSTREAM, f"pulls?state=all&head={head}")
    if existing:
        pr = existing[0]
        if pr["state"] == "closed" and not pr["merged_at"]:
            raise ValueError("Submission was closed without merging: " + pr["html_url"])
        print(pr["html_url"])
        return
    # A first listing can span multiple previews. Keep its review in one PR.
    first = f"New package: {PACKAGE} version "
    query = f"repo:{UPSTREAM}+is:pr+is:open+author:{FORK.split('/')[0]}+in:title+{PACKAGE}"
    for pr in json.loads(subprocess.check_output(
            ["gh", "api", "search/issues?q=" + query], text=True))["items"]:
        if pr["title"].startswith(first):
            raise ValueError("First listing still under review. Retry after merge: " + pr["html_url"])
    title = f"Update: {PACKAGE} to {version}"
    entries = [dict(path=f"{ROOT}/{version}/{p.name}", mode="100644", type="blob",
                    content=p.read_text()) for p in sorted(folder.glob("*.yaml"))]
    if len(entries) != 3:
        raise ValueError("Expected exactly three manifests")
    ref = "refs/heads/" + branch
    refs = api(FORK, "git/matching-refs/heads/" + branch)
    retry = any(r["ref"] == ref for r in refs)
    base = api(FORK, "commits/" + branch) if retry else api(UPSTREAM, "commits/master")
    tree = api(FORK, "git/trees", base_tree=base["commit"]["tree"]["sha"], tree=entries)
    unchanged = tree["sha"] == base["commit"]["tree"]["sha"]
    if retry and not unchanged:
        raise ValueError("Existing submission branch differs. Review before retrying.")
    if not retry:
        if unchanged:
            print("Already published", tag)
            return
        commit = api(FORK, "git/commits", message=title, parents=[base["sha"]], tree=tree["sha"])
        api(FORK, "git/refs", ref=ref, sha=commit["sha"])
    pr = api(UPSTREAM, "pulls", title=title, head=head, base="master",
             body=f"Publish the AXIS portable x64 and ARM64 clients for [{tag}](https://github.com/{SOURCE}/releases/tag/{tag}). Both ZIPs were checked against SHA256SUMS. No driver installation.")
    print(pr["html_url"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tag")
    parser.add_argument("--submit", metavar="TESTED_SHA256", help="Submit only the tested manifests")
    parser.add_argument("--out", type=Path, default=Path("winget"))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(["gh", "release", "download", args.tag, "-R", SOURCE, "-D", tmp,
                        "-p", "axis-windows-*.zip", "-p", "SHA256SUMS"], check=True)
        folder = Path(tmp) / "submission" if args.submit else args.out
        stage(args.tag, Path(tmp), folder)
        digest = hashlib.sha256()
        for manifest in sorted(folder.glob("*.yaml")):
            digest.update(manifest.read_bytes())
        if args.submit:
            if args.submit != digest.hexdigest():
                raise ValueError("Manifests changed after Windows validation")
            submit(args.tag, folder)
        else:
            print(digest.hexdigest())
