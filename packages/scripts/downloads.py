"""Render Xtrim download choices from the final GitHub release inventory."""
import json
import re
import sys
from pathlib import Path


def downloads(tag, names):
    if not re.fullmatch(r"v[1-9][0-9]*", tag):
        raise ValueError(tag)
    remaining = set(names)
    version = tag[1:] + ".0.0"

    def link(label, name):
        if name not in remaining:
            raise ValueError(f"Missing or repeated download: {name}")
        remaining.remove(name)
        return f"[{label}](https://github.com/Zichao-xu/Xtrim/releases/download/{tag}/{name})"

    def pair(pattern, labels=("x64", "ARM64"), arch=("amd64", "arm64")):
        return " · ".join(link(label, pattern.format(cpu)) for label, cpu in zip(labels, arch))

    linux = ("x86_64", "aarch64")
    router = ("x86_64", "aarch64_cortex-a53")
    mac = ""
    if "Xtrim-macOS.dmg" in remaining:
        mac = "- macOS 14+ · Xtrim Pro · " + link("Apple Silicon / Apple 芯片", "Xtrim-macOS.dmg") + "\n"
    guide = f"""## Apps · 应用下载

- Android 9+ (64-bit / 64 位) · **{link("Universal (recommended) / 通用版（推荐）", "Xtrim-Android.apk")}** · {link("ARM64", "Xtrim-Android-arm64.apk")} · {link("x86_64", "Xtrim-Android-x86_64.apk")}
- iPhone / iPad (iOS 15+) · {link("IPA", "Xtrim-iOS.ipa")} · Self-signing required / 需自签
{mac}
## Binaries · 二进制下载

**Command line · 命令行 (ZIP)**

- Windows · {pair("xtrim-windows-{}.zip", ("x64 (Intel / AMD)", "ARM64"))}
- macOS · {pair("xtrim-darwin-{}.zip", ("Intel", "Apple Silicon / Apple 芯片"))}

**Linux**

- Debian / Ubuntu (DEB) · {pair(f"xtrim_{version}-1_{{}}.deb")}
- Fedora / RHEL (RPM) · {pair(f"xtrim-{version}-1.{{}}.rpm", arch=linux)}
- Arch Linux (Pacman) · {pair(f"xtrim-{version}-1-{{}}.pkg.tar.zst", arch=linux)}
- Alpine Linux (APK) · {pair(f"xtrim_{version}-r1_{{}}.apk", arch=linux)}
- Portable / 通用 (ZIP) · {pair("xtrim-linux-{}.zip")}

**OpenWrt**

- IPK (opkg) · {pair(f"openwrt-xtrim_{version}-1_{{}}.ipk", router, router)}
- APK · {pair(f"openwrt-xtrim-{version}-r1_{{}}.apk", router, router)}

[Linux & OpenWrt repositories / 软件源](https://zichao-xu.github.io/Xtrim/)

## Checksums · 文件校验

{link("SHA256SUMS", "SHA256SUMS")}"""
    if remaining:
        raise ValueError(f"Unlisted release assets: {sorted(remaining)}")
    return guide


def render(tag, names, body):
    guide = downloads(tag, names)
    title = f"# Xtrim {tag}"
    if body.startswith(title + "\n"):
        body = body[len(title):].lstrip()
    return f"{title}\n\n{guide}\n\n---\n\n{body}"


def readme(text, tag, names):
    start, end = "<!-- downloads -->", "<!-- /downloads -->"
    if text.count(start) != 1 or text.count(end) != 1:
        raise ValueError("Expected one README download section")
    before, rest = text.split(start)
    _, after = rest.split(end)
    notes = f"[**{tag}** · Release notes / 更新说明](https://github.com/Zichao-xu/Xtrim/releases/tag/{tag})"
    return f"{before}{start}\n{notes}\n\n{downloads(tag, names)}\n{end}{after}"


if __name__ == "__main__":
    release = json.load(sys.stdin)
    assets = release["assets"]
    if any(a["state"] != "uploaded" or not a["size"] for a in assets):
        sys.exit("Incomplete release upload")
    tag, names = release["tagName"], [a["name"] for a in assets]
    if sys.argv[1:] == ["--readme"]:
        path = Path("README.md")
        path.write_text(readme(path.read_text(), tag, names))
    else:
        sys.stdout.write(render(tag, names, release["body"]))
