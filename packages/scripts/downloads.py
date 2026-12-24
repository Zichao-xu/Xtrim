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
        mac = "- Mac 图形版（macOS 14 及以上） · " + link("Apple 芯片（M 系列）", "Xtrim-macOS.dmg") + "\n"
    guide = f"""## App 下载（图形界面）

想打开应用直接操作，请选这里。本版 Windows 仅提供命令行程序。

- Android 手机、平板和电视（Android 9 及以上，64 位） · **{link("通用版（推荐）", "Xtrim-Android.apk")}** · {link("仅 ARM64", "Xtrim-Android-arm64.apk")} · {link("仅 x86_64", "Xtrim-Android-x86_64.apk")}
- iPhone 和 iPad（系统 15 及以上） · {link("下载 IPA", "Xtrim-iOS.ipa")}，需自行签名
{mac}
## 二进制下载（命令行和系统软件包）

以下程序没有图形界面，可在终端里使用，也可部署到服务器或路由器。

**Windows 和 Mac（ZIP）**

- Windows 命令行 · {pair("xtrim-windows-{}.zip", ("Intel / AMD 64 位（大多数电脑）", "ARM64（如骁龙）"))}
- Mac 命令行 · {pair("xtrim-darwin-{}.zip", ("Intel", "Apple 芯片（M 系列）"))}

**Linux 服务器和电脑**

Intel 和 AMD 处理器选 x64，64 位 ARM 处理器选 ARM64。

- Debian / Ubuntu（DEB） · {pair(f"xtrim_{version}-1_{{}}.deb")}
- Fedora / RHEL（RPM） · {pair(f"xtrim-{version}-1.{{}}.rpm", arch=linux)}
- Arch Linux（Pacman） · {pair(f"xtrim-{version}-1-{{}}.pkg.tar.zst", arch=linux)}
- Alpine Linux（APK） · {pair(f"xtrim_{version}-r1_{{}}.apk", arch=linux)}
- 通用命令行（ZIP） · {pair("xtrim-linux-{}.zip")}

**OpenWrt 路由器**

按路由器的软件包管理器和架构选择。这里的 APK 仅供 OpenWrt 使用。

- opkg（IPK） · {pair(f"openwrt-xtrim_{version}-1_{{}}.ipk", router, router)}
- apk（APK） · {pair(f"openwrt-xtrim-{version}-r1_{{}}.apk", router, router)}

[Linux 和 OpenWrt 软件源](https://zichao-xu.github.io/Xtrim/)

## 文件校验

{link("下载 SHA256 校验值", "SHA256SUMS")}（含 App 和二进制文件）"""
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
