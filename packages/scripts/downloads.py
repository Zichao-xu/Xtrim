# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Render Xtrim download choices from the final GitHub release inventory."""
import json
import re
import sys
from pathlib import Path


BASE = "https://github.com/Zichao-xu/Xtrim"
PRO = "https://github.com/Zichao-xu/Xtrim-Pro/releases/latest/download"


def chinese_notes(tag):
    return f"{BASE}/blob/main/docs/releases/{tag}.zh-CN.md"


def downloads(tag, names, zh=False, home=False):
    def label(en, cn):
        return cn if zh else en

    if not re.fullmatch(r"v[1-9][0-9]*", tag):
        raise ValueError(tag)
    remaining = set(names)
    version = tag[1:] + ".0.0"

    def link(label, name):
        if name not in remaining:
            raise ValueError(f"Missing or repeated download: {name}")
        remaining.remove(name)
        return f"[{label}]({BASE}/releases/download/{tag}/{name})"

    def pair(pattern, labels=("x64", "ARM64"), arch=("amd64", "arm64")):
        return " · ".join(link(label, pattern.format(cpu)) for label, cpu in zip(labels, arch))

    linux = ("x86_64", "aarch64")
    router = ("x86_64", "aarch64_cortex-a53")
    mac = ""
    sums = link("SHA256SUMS", "SHA256SUMS")
    if int(tag[1:]) >= 65:  # first release with corresponding source as an asset
        sums += " · " + link(label("Corresponding source (AGPLv3)", "对应源码（AGPLv3）"), "Xtrim-Source.tar.gz")
    if home:  # The native Mac app is released by Xtrim Pro. Homepages always link its latest build.
        mac = f"- macOS 14+ · Xtrim Pro · [{label('Apple Silicon', 'Apple 芯片')}]({PRO}/Xtrim-macOS.dmg)\n"
        sums = sums.replace("[SHA256SUMS]", f"[Xtrim {tag}]") + f" · [Xtrim Pro]({PRO}/SHA256SUMS)"
    driver = "\n- Xtrim Pro · " + link(label("Optional Apple Silicon kernel extension", "Apple 芯片可选内核扩展"),
                                       "axis-kext-darwin-arm64.zip")
    windows = ""
    if int(tag[1:]) >= 69:
        recommended = link(label("Universal setup (recommended)", "通用安装向导（推荐）"), "Xtrim-Windows-universal-Setup.exe")
        windows = f"- Windows 10/11 · **{recommended}** · {pair('Xtrim-Windows-{}-Setup.exe', ('AMD64', 'ARM64'))}\n"
    guide = f"""## {label("Apps", "应用下载")}

- Android 9+ ({label("64-bit", "64 位")}) · **{link(label("Universal (recommended)", "通用版（推荐）"), "Xtrim-Android.apk")}** · {link("ARM64", "Xtrim-Android-arm64.apk")} · {link("x86_64", "Xtrim-Android-x86_64.apk")}
- iPhone / iPad (iOS 15+) · {link("IPA", "Xtrim-iOS.ipa")} · {label("Self-signing required", "需自签")}
{windows}{mac}
## {label("Binaries", "二进制下载")}

**{label("Command line", "命令行")} (ZIP)**

- Windows · {pair("xtrim-windows-{}.zip", ("x64 (Intel / AMD)", "ARM64"))}
- macOS · {pair("xtrim-darwin-{}.zip", ("Intel", label("Apple Silicon", "Apple 芯片")))}{driver}

**Linux**

- Debian / Ubuntu (DEB) · {pair(f"xtrim_{version}-1_{{}}.deb")}
- Fedora / RHEL (RPM) · {pair(f"xtrim-{version}-1.{{}}.rpm", arch=linux)}
- Arch Linux (Pacman) · {pair(f"xtrim-{version}-1-{{}}.pkg.tar.zst", arch=linux)}
- Alpine Linux (APK) · {pair(f"xtrim_{version}-r1_{{}}.apk", arch=linux)}
- {label("Portable", "通用")} (ZIP) · {pair("xtrim-linux-{}.zip")}

**OpenWrt**

- IPK (opkg) · {pair(f"openwrt-xtrim_{version}-1_{{}}.ipk", router, router)}
- APK · {pair(f"openwrt-xtrim-{version}-r1_{{}}.apk", router, router)}

[{label("Linux & OpenWrt repositories", "Linux 和 OpenWrt 软件源")}](https://zichao-xu.github.io/Xtrim/{'zh-CN.html' if zh else ''})

## {label("Checksums", "文件校验")}

{sums}"""
    if remaining:
        raise ValueError(f"Unlisted release assets: {sorted(remaining)}")
    return guide


def render(tag, names, body, zh=False):
    guide = downloads(tag, names, zh)
    switch = (f"[English]({BASE}/releases/tag/{tag})" if zh
              else f"[简体中文]({chinese_notes(tag)})")
    title = f"# Xtrim {tag}"
    if body.startswith(f"{title}\n\n{switch}\n") and "\n---\n\n" in body:
        body = body.split("\n---\n\n", 1)[1]
    if body.startswith(title + "\n"):
        body = body[len(title):].lstrip()
    return f"{title}\n\n{switch}\n\n{guide}\n\n---\n\n{body}"


def readme(text, tag, names, zh=False):
    start, end = "<!-- downloads -->", "<!-- /downloads -->"
    if text.count(start) != 1 or text.count(end) != 1:
        raise ValueError("Expected one README download section")
    before, rest = text.split(start)
    _, after = rest.split(end)
    notes = (f"[**{tag}** · 更新说明]({chinese_notes(tag)})" if zh
             else f"[**{tag}** · Release notes]({BASE}/releases/tag/{tag})")
    return f"{before}{start}\n{notes}\n\n{downloads(tag, names, zh, home=True)}\n{end}{after}"


if __name__ == "__main__":
    release = json.load(sys.stdin)
    assets = release["assets"]
    if any(a["state"] != "uploaded" or not a["size"] for a in assets):
        sys.exit("Incomplete release upload")
    tag, names = release["tagName"], [a["name"] for a in assets]
    if sys.argv[1:] == ["--readme"]:
        for zh, suffix in [(False, ""), (True, ".zh-CN")]:
            path = Path(f"README{suffix}.md")
            path.write_text(readme(path.read_text(), tag, names, zh))
            notes = Path(f"docs/releases/{tag}{suffix}.md")
            notes.write_text(render(tag, names, notes.read_text(), zh))
    else:
        sys.stdout.write(render(tag, names, release["body"]))
