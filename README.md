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

Connect your devices over a private network powered by [AXIS](https://github.com/Zichao-xu/AXIS). Choose which device routes your traffic.

用 AXIS 把设备连成私有网络，自由选择出口设备。

<!-- downloads -->
[**v57** · Release notes / 更新说明](https://github.com/Zichao-xu/Xtrim/releases/tag/v57)

## Apps · 应用下载

- Android 9+ (64-bit / 64 位) · **[Universal (recommended) / 通用版（推荐）](https://github.com/Zichao-xu/Xtrim/releases/download/v57/Xtrim-Android.apk)** · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/Xtrim-Android-arm64.apk) · [x86_64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/Xtrim-Android-x86_64.apk)
- iPhone / iPad (iOS 15+) · [IPA](https://github.com/Zichao-xu/Xtrim/releases/download/v57/Xtrim-iOS.ipa) · Self-signing required / 需自签
- macOS 14+ · Xtrim Pro · [Apple Silicon / Apple 芯片](https://github.com/Zichao-xu/Xtrim/releases/download/v57/Xtrim-macOS.dmg)

## Binaries · 二进制下载

**Command line · 命令行 (ZIP)**

- Windows · [x64 (Intel / AMD)](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim-windows-amd64.zip) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim-windows-arm64.zip)
- macOS · [Intel](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim-darwin-amd64.zip) · [Apple Silicon / Apple 芯片](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim-darwin-arm64.zip)

**Linux**

- Debian / Ubuntu (DEB) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim_57.0.0-1_amd64.deb) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim_57.0.0-1_arm64.deb)
- Fedora / RHEL (RPM) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim-57.0.0-1.x86_64.rpm) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim-57.0.0-1.aarch64.rpm)
- Arch Linux (Pacman) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim-57.0.0-1-x86_64.pkg.tar.zst) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim-57.0.0-1-aarch64.pkg.tar.zst)
- Alpine Linux (APK) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim_57.0.0-r1_x86_64.apk) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim_57.0.0-r1_aarch64.apk)
- Portable / 通用 (ZIP) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim-linux-amd64.zip) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/xtrim-linux-arm64.zip)

**OpenWrt**

- IPK (opkg) · [x86_64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/openwrt-xtrim_57.0.0-1_x86_64.ipk) · [aarch64_cortex-a53](https://github.com/Zichao-xu/Xtrim/releases/download/v57/openwrt-xtrim_57.0.0-1_aarch64_cortex-a53.ipk)
- APK · [x86_64](https://github.com/Zichao-xu/Xtrim/releases/download/v57/openwrt-xtrim-57.0.0-r1_x86_64.apk) · [aarch64_cortex-a53](https://github.com/Zichao-xu/Xtrim/releases/download/v57/openwrt-xtrim-57.0.0-r1_aarch64_cortex-a53.apk)

[Linux & OpenWrt repositories / 软件源](https://zichao-xu.github.io/Xtrim/)

## Checksums · 文件校验

[SHA256SUMS](https://github.com/Zichao-xu/Xtrim/releases/download/v57/SHA256SUMS)
<!-- /downloads -->

## Build · 从源码构建

| Target / 平台 | Command / 命令 |
| --- | --- |
| macOS / Linux CLI · 命令行 | `make all` |
| Tests · 测试 | `make test` |
| macOS app · 普通版应用 (Flutter + Xcode) | `sh app/build.sh` |

The native Mac app from v57 now lives in [Xtrim Pro](https://github.com/Zichao-xu/Xtrim-Pro). Build the new Flutter app locally with the command above.

v57 原生 Mac 应用已迁至 Xtrim Pro。普通版可用上面的命令在本地构建。

[iPhone / iPad](platforms/ios/README.md) · [Android](platforms/ios/android/README.md) · [Packages / 软件包](packages/README.md) · [CLI / 命令行](docs/cli.md)

[Design / 产品定位](docs/positioning.md) · [Mesh / 组网](docs/mesh.md) · [Exits / 出口](docs/exit-selection.md) · [Privacy / 隐私](PRIVACY.md) · [License / 许可](LICENSE)
