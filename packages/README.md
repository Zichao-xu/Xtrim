# Packages

[简体中文](README.zh-CN.md)

The program `xtrim`, with the AXIS engine inside, ships as one bundle per platform and as native Linux and OpenWrt packages. They are part of the one Xtrim release that covers every platform.

## Install

Run once per device, as root, with wget and CA certificates installed. Review the script first.

```sh
wget -O /tmp/xtrim-setup.sh https://zichao-xu.github.io/Xtrim/setup.sh && sh /tmp/xtrim-setup.sh
```

It checks the public key, adds the repository and refreshes the index.

| System | Architecture | Install |
| --- | --- | --- |
| Debian, Ubuntu | amd64, arm64 | `apt install xtrim` |
| Fedora and other RPM systems | x86_64, aarch64 | `dnf install xtrim` or `yum install xtrim` |
| Arch Linux | x86_64, aarch64 | `pacman -Syu xtrim` |
| Alpine Linux | x86_64, aarch64 | `apk add xtrim` |
| OpenWrt | x86_64, aarch64_cortex-a53 | `opkg install xtrim` or `apk add xtrim` |

Later updates come through the same package manager. The packages have no runtime dependencies and need TUN. State lives in `/var/lib/xtrim`, on OpenWrt in `/etc/xtrim`. The OpenWrt package adds a procd service and `xtrim gateway`.

On macOS and Windows, unpack the release ZIP and keep its files together. Direct downloads are unsigned, check them against `SHA256SUMS`.

## Publish

Xtrim clients ship together, independently of Xtrim Pro, under one version and one `vN` tag.

1. Raise the version in [pubspec.yaml](../platforms/ios/pubspec.yaml), write separate English and Chinese notes in `docs/releases/vN.md` and `docs/releases/vN.zh-CN.md` without a download table and push to `main`. Refresh the Flutter lockfile in app/ and run make test.
2. Run `sh packages/mac.sh` on the Mac. It tests and builds the macOS programs and the iOS app there, puts them in a draft and starts [Release](../.github/workflows/release.yml), which runs the other checks and adds the other platforms from the same commit.
3. When Release succeeds, run `sh packages/publish.sh` on the Mac that holds the Android key. It signs and uploads the Android packages, generates the [download guide](scripts/downloads.py) from the final draft assets, publishes the release and starts [Package feeds](../.github/workflows/feeds.yml), which signs the six Linux and OpenWrt repositories, installs from them and deploys them to GitHub Pages. Until that succeeds the previous repositories stay online.

After publication, [README downloads](../.github/workflows/downloads.yml) refreshes both homepages and both release guides from the latest stable release. The Mac app link on the homepages always points to the latest Xtrim Pro release.

If a package is missing or has no download label, publication stops with the draft intact. Update the guide when changing package formats or OS requirements.

The v58 tag is reserved for the Mac transition. Use v59 or higher for the next cross-platform release. Mac v57 checks this repository for updates. Mac v58 checks [Xtrim Pro](https://github.com/Zichao-xu/Xtrim-Pro). Keep the [transition DMG](https://github.com/Zichao-xu/Xtrim/releases/download/v58/Xtrim-macOS.dmg) available to users who missed v58 and reserve its filename for the native client.

To move to a newer AXIS, change `rev` and its tag in `axis.sh` and the checksum in [engine.sh](scripts/engine.sh).

## Signing keys

[keys.sh](keys.sh) created the keys, stored the private halves as secrets of the `github-pages` environment, which only `main` can use, and kept a copy in `~/.local/share/xtrim-keys`. Back that folder up. The public halves in [feeds](feeds) are what devices receive. The publisher checks every signature against them, so a wrong key stops the release.

## Not switched yet

- **WinGet:** `scripts/winget.py` and the open submission still describe the AXIS client.
- **Engine updates:** none of its own. The engine is part of `xtrim` and moves with it.
