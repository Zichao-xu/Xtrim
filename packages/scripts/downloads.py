"""Render Xtrim download choices from the final GitHub release inventory."""
import json
import re
import sys


def render(tag, names, body):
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
        mac = "- macOS 14+ · " + link("Apple 芯片", "Xtrim-macOS.dmg") + "\n"
    guide = f"""## App 下载

- Android 9+（64 位） · **{link("通用版（推荐）", "Xtrim-Android.apk")}** · {link("ARM64", "Xtrim-Android-arm64.apk")} · {link("x86_64", "Xtrim-Android-x86_64.apk")}
- iPhone / iPad（iOS 15+） · {link("IPA", "Xtrim-iOS.ipa")}（需自签）
{mac}
## 二进制下载

**命令行（ZIP）**

- Windows · {pair("xtrim-windows-{}.zip", ("x64（Intel / AMD）", "ARM64"))}
- macOS · {pair("xtrim-darwin-{}.zip", ("Intel", "Apple 芯片"))}

**Linux**

- Debian / Ubuntu（DEB） · {pair(f"xtrim_{version}-1_{{}}.deb")}
- Fedora / RHEL（RPM） · {pair(f"xtrim-{version}-1.{{}}.rpm", arch=linux)}
- Arch Linux（Pacman） · {pair(f"xtrim-{version}-1-{{}}.pkg.tar.zst", arch=linux)}
- Alpine Linux（APK） · {pair(f"xtrim_{version}-r1_{{}}.apk", arch=linux)}
- 通用（ZIP） · {pair("xtrim-linux-{}.zip")}

**OpenWrt**

- IPK（opkg） · {pair(f"openwrt-xtrim_{version}-1_{{}}.ipk", router, router)}
- APK · {pair(f"openwrt-xtrim-{version}-r1_{{}}.apk", router, router)}

[Linux 和 OpenWrt 软件源](https://zichao-xu.github.io/Xtrim/)

## 文件校验

{link("SHA256SUMS", "SHA256SUMS")}"""
    if remaining:
        raise ValueError(f"Unlisted release assets: {sorted(remaining)}")
    title = f"# Xtrim {tag}"
    if body.startswith(title + "\n"):
        body = body[len(title):].lstrip()
    return f"{title}\n\n{guide}\n\n---\n\n{body}"


if __name__ == "__main__":
    release = json.load(sys.stdin)
    assets = release["assets"]
    if any(a["state"] != "uploaded" or not a["size"] for a in assets):
        sys.exit("Incomplete release upload")
    sys.stdout.write(render(release["tagName"], [a["name"] for a in assets], release["body"]))
