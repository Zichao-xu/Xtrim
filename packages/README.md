# Packages

The programs `xtrim`, `xtrim-mesh` and the engine `axis` ship as one bundle per platform and as native Linux and OpenWrt packages. They are part of the one Xtrim release that covers every platform.

## Install · 安装

Run once per device, as root, with wget and CA certificates installed. Review the script first.

每台设备只需配置一次。请先检查脚本，安装 wget 和 CA 证书后以 root 身份运行。

```sh
wget -O /tmp/xtrim-setup.sh https://zichao-xu.github.io/Xtrim/setup.sh && sh /tmp/xtrim-setup.sh
```

It checks the public key, adds the repository and refreshes the index.

脚本会核对公钥、添加软件源并刷新索引。

| System / 系统 | Architecture / 架构 | Install / 安装 |
| --- | --- | --- |
| Debian, Ubuntu | amd64, arm64 | `apt install xtrim` |
| Fedora and other RPM systems | x86_64, aarch64 | `dnf install xtrim` or `yum install xtrim` |
| Arch Linux | x86_64, aarch64 | `pacman -Syu xtrim` |
| Alpine Linux | x86_64, aarch64 | `apk add xtrim` |
| OpenWrt | x86_64, aarch64_cortex-a53 | `opkg install xtrim` or `apk add xtrim` |

Later updates come through the same package manager. The packages have no runtime dependencies and need TUN. State lives in `/var/lib/xtrim`, on OpenWrt in `/etc/xtrim`. The OpenWrt package adds a procd service and `xtrim gateway`.

后续用系统包管理器更新。软件包无运行时依赖，需要 TUN 支持。数据保存在 `/var/lib/xtrim`，OpenWrt 使用 `/etc/xtrim`，另含 procd 服务和 `xtrim gateway`。

On macOS and Windows, unpack the release ZIP and keep its files together. Direct downloads are unsigned, check them against `SHA256SUMS`.

macOS 和 Windows 用户请解压 ZIP，并将文件放在同一目录。直接下载的压缩包未签名，请对照 `SHA256SUMS` 校验。

## Publish

Xtrim clients ship together, independently of Xtrim Pro, under one version and one `vN` tag.

1. Raise the version in [pubspec.yaml](../platforms/ios/pubspec.yaml), write `## Release notes` followed by `## 更新说明` in `docs/releases/vN.md` without a download table and push to `main`. Refresh the Flutter lockfile in app/ and run make test.
2. Start [Release](../.github/workflows/release.yml). It runs every check, builds all platforms from that commit and collects them in a draft.
3. Run `sh packages/publish.sh` on the Mac that holds the Android key. It signs and uploads the Android packages, generates the [download guide](scripts/downloads.py) from the final draft assets, publishes the release and starts [Package feeds](../.github/workflows/feeds.yml), which signs the six Linux and OpenWrt repositories, installs from them and deploys them to GitHub Pages. Until that succeeds the previous repositories stay online.

After publication, [README downloads](../.github/workflows/downloads.yml) refreshes the homepage from the latest stable release.

If a package is missing or has no download label, publication stops with the draft intact. Update the guide when changing package formats or OS requirements.

Mac v57 and earlier check this repository for updates. Coordinate the first post-split release with [Xtrim Pro](https://github.com/Zichao-xu/Xtrim-Pro). Attach its transition build as `Xtrim-macOS.dmg` to the draft before signing and publishing. Keep that filename reserved for the native app. New Pro builds check their own repository.

To move to a newer AXIS, change `rev` and its tag in `axis.sh` and the checksum in [engine.sh](scripts/engine.sh).

## Signing keys

[keys.sh](keys.sh) created the keys, stored the private halves as secrets of the `github-pages` environment, which only `main` can use, and kept a copy in `~/.local/share/xtrim-keys`. Back that folder up. The public halves in [feeds](feeds) are what devices receive. The publisher checks every signature against them, so a wrong key stops the release.

## Not switched yet

- **WinGet:** `scripts/winget.py` and the open submission still describe the AXIS client.
- **Engine updates:** `scripts/engine-feed.sh` and [cli/engineupdate](../cli/engineupdate) still use the AXIS feed, which stays at v29. New releases carry their engine.
