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

<p align="center" dir="ltr"><strong>English</strong> · <a href="README.zh-CN.md">简体中文</a></p>

Connect your devices over a private network powered by [AXIS](https://github.com/Zichao-xu/AXIS). Choose which device routes your traffic.

<!-- downloads -->
[**v71** · Release notes](https://github.com/Zichao-xu/Xtrim/releases/tag/v71)

## Apps

- Android 9+ (64-bit) · **[Universal (recommended)](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Android.apk)** · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Android-arm64.apk) · [x86_64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Android-x86_64.apk)
- iPhone / iPad (iOS 15+) · [IPA](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-iOS.ipa) · Self-signing required
- Windows 10/11 · **[Universal setup (recommended)](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Windows-universal-Setup.exe)** · [AMD64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Windows-amd64-Setup.exe) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Windows-arm64-Setup.exe)
- macOS 14+ · Xtrim Pro · [Apple Silicon](https://github.com/Zichao-xu/Xtrim-Pro/releases/latest/download/Xtrim-macOS.dmg)

## Binaries

**Command line (ZIP)**

- Windows · [x64 (Intel / AMD)](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-windows-amd64.zip) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-windows-arm64.zip)
- macOS · [Intel](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-darwin-amd64.zip) · [Apple Silicon](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-darwin-arm64.zip)
- Xtrim Pro · [Optional Apple Silicon kernel extension](https://github.com/Zichao-xu/Xtrim/releases/download/v71/axis-kext-darwin-arm64.zip)

**Linux**

- Debian / Ubuntu (DEB) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim_71.0.0-1_amd64.deb) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim_71.0.0-1_arm64.deb)
- Fedora / RHEL (RPM) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-71.0.0-1.x86_64.rpm) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-71.0.0-1.aarch64.rpm)
- Arch Linux (Pacman) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-71.0.0-1-x86_64.pkg.tar.zst) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-71.0.0-1-aarch64.pkg.tar.zst)
- Alpine Linux (APK) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim_71.0.0-r1_x86_64.apk) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim_71.0.0-r1_aarch64.apk)
- Portable (ZIP) · [x64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-linux-amd64.zip) · [ARM64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/xtrim-linux-arm64.zip)

**OpenWrt**

- IPK (opkg) · [x86_64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/openwrt-xtrim_71.0.0-1_x86_64.ipk) · [aarch64_cortex-a53](https://github.com/Zichao-xu/Xtrim/releases/download/v71/openwrt-xtrim_71.0.0-1_aarch64_cortex-a53.ipk)
- APK · [x86_64](https://github.com/Zichao-xu/Xtrim/releases/download/v71/openwrt-xtrim-71.0.0-r1_x86_64.apk) · [aarch64_cortex-a53](https://github.com/Zichao-xu/Xtrim/releases/download/v71/openwrt-xtrim-71.0.0-r1_aarch64_cortex-a53.apk)

[Linux & OpenWrt repositories](https://zichao-xu.github.io/Xtrim/)

## Checksums

[Xtrim v71](https://github.com/Zichao-xu/Xtrim/releases/download/v71/SHA256SUMS) · [Corresponding source (AGPLv3)](https://github.com/Zichao-xu/Xtrim/releases/download/v71/Xtrim-Source.tar.gz) · [Xtrim Pro](https://github.com/Zichao-xu/Xtrim-Pro/releases/latest/download/SHA256SUMS)
<!-- /downloads -->

## Build

| Target | Command |
| --- | --- |
| macOS / Linux CLI | `make all` |
| Tests | `make test` |
| macOS app (Flutter + Xcode) | `sh platforms/macos/build.sh` |

The native Mac app from v57 now lives in [Xtrim Pro](https://github.com/Zichao-xu/Xtrim-Pro). Build the new Flutter app locally with the command above.

## Documentation

[iPhone / iPad](platforms/ios/README.md) · [Android](platforms/ios/android/README.md) · [Packages](packages/README.md) · [CLI](docs/cli.md)

[Design](docs/positioning.md) · [Mesh](docs/mesh.md) · [Exits](docs/exit-selection.md) · [Privacy](PRIVACY.md) · [License](LICENSE)

Xtrim ships under [AGPL-3.0-only](LICENSE). Connect is dual-licensed under GPL-2.0-only OR Apache-2.0. See [licensing by directory, source and commercial options](LICENSING.md).
