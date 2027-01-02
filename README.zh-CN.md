<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="branding/xtrim-dark.png">
    <img src="branding/xtrim-light.png" width="112" height="112" alt="Xtrim">
  </picture>
</p>

<h1 align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="branding/xtrim-wordmark-dark.png">
    <img src="branding/xtrim-wordmark-light.png" width="300" alt="Xtrim">
  </picture>
</h1>

<p align="center" dir="ltr"><a href="README.md">English</a> · <strong>简体中文</strong></p>

用 [AXIS](https://github.com/Zichao-xu/AXIS) 把设备连成私有网络，自由选择出口设备。

<!-- downloads -->
[**v71** · 更新说明](https://github.com/Zichao-xu/Xtrim/blob/main/docs/releases/v71.zh-CN.md)

## 应用下载

- Android 9+ (64 位) · **[通用版（推荐）](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Android.apk)** · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Android-arm64.apk) · [x86_64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Android-x86_64.apk)
- iPhone / iPad (iOS 15+) · [IPA](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-iOS.ipa) · 需自签
- Windows 10/11 · **[通用安装向导（推荐）](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Windows-universal-Setup.exe)** · [AMD64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Windows-amd64-Setup.exe) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Windows-arm64-Setup.exe)
- macOS 14+ · Xtrim Pro · [Apple 芯片](https://github.com/Zichao-xu/Xtrim-Pro/releases/latest/download/Xtrim-macOS.dmg)

## 二进制下载

**命令行 (ZIP)**

- Windows · [x64 (Intel / AMD)](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-windows-amd64.zip) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-windows-arm64.zip)
- macOS · [Intel](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-darwin-amd64.zip) · [Apple 芯片](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-darwin-arm64.zip)
- Xtrim Pro · [Apple 芯片可选内核扩展](https://github.com/Zichao-xu/Xtrim/releases/download/v71/axis-kext-darwin-arm64.zip)

**Linux**

- Debian / Ubuntu (DEB) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim_71.0.0-1_amd64.deb) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim_71.0.0-1_arm64.deb)
- Fedora / RHEL (RPM) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-71.0.0-1.x86_64.rpm) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-71.0.0-1.aarch64.rpm)
- Arch Linux (Pacman) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-71.0.0-1-x86_64.pkg.tar.zst) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-71.0.0-1-aarch64.pkg.tar.zst)
- Alpine Linux (APK) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim_71.0.0-r1_x86_64.apk) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim_71.0.0-r1_aarch64.apk)
- 通用 (ZIP) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-linux-amd64.zip) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-linux-arm64.zip)

**OpenWrt**

- IPK (opkg) · [x86_64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/openwrt-xtrim_71.0.0-1_x86_64.ipk) · [aarch64_cortex-a53](https://github.com/Zichao-xu/Xtrim/releases/download/v71/openwrt-xtrim_71.0.0-1_aarch64_cortex-a53.ipk)
- APK · [x86_64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/openwrt-xtrim-71.0.0-r1_x86_64.apk) · [aarch64_cortex-a53](https://github.com/Zichao-xu/Xtrim/releases/download/v71/openwrt-xtrim-71.0.0-r1_aarch64_cortex-a53.apk)

[Linux 和 OpenWrt 软件源](https://zichao-xu.github.io/Xtrim/zh-CN.html)

## 文件校验

[Xtrim v71](https://github.com/Zichao-xu/Xtrim/releases/download/v71/SHA256SUMS) · [对应源码（AGPLv3）](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Source.tar.gz) · [Xtrim Pro](https://github.com/Zichao-xu/Xtrim-Pro/releases/latest/download/SHA256SUMS)
<!-- /downloads -->

## 从源码构建

| 平台 | 命令 |
| --- | --- |
| macOS / Linux 命令行 | `make all` |
| 测试 | `make test` |
| macOS 普通版 (Flutter + Xcode) | `sh platforms/macos/build.sh` |

v57 原生 Mac 应用已迁至 [Xtrim Pro](https://github.com/Zichao-xu/Xtrim-Pro)。普通版可用上面的命令在本地构建。

## 文档

[iPhone / iPad](platforms/ios/README.md) · [Android](platforms/ios/android/README.md) · [软件包](packages/README.zh-CN.md) · [命令行](docs/cli.md)

[产品定位](docs/positioning.md) · [组网](docs/mesh.md) · [出口](docs/exit-selection.md) · [隐私](PRIVACY.md) · [许可](LICENSE)

Xtrim 整体按 [AGPL-3.0-only](LICENSE) 分发。Connect 通用连接库可选 GPL-2.0-only 或 Apache-2.0。详见[分目录许可、源码与商业授权](LICENSING.md)。
