# Packages

[简体中文](README.zh-CN.md)

From the repository root, run `sh axis.sh` to prepare the pinned engine and `sh packages/linux.sh` to build both Linux archives in `build/packages`. The macOS, Linux and Windows client builds share [one source list](../cli/build.sh). Mobile hosts use the [packet adapter](../mesh/ios/packet-flow.sh) with DNS supplied by their OS.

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

Later updates come through the same package manager and restart a running service. The packages have no runtime dependencies and need TUN. State lives in `/var/lib/xtrim`, on OpenWrt in `/etc/xtrim`. The OpenWrt package adds a procd service and `xtrim gateway`.

This source tree supports OpenWrt gateways with fw4 or legacy fw3. After an administrator grants the exit role, run `xtrim gateway on` on the device. An fw3 IPv4 exit needs forwarding, masquerading on the default uplink zone, iptables-save, iptables-restore and dnsmasq. A LAN uplink does not grant access to the LAN without a signed subnet. Run `xtrim gateway sync` after changing roles or uplinks and `xtrim gateway off` to remove the local gateway rules.

On macOS and Windows, unpack the release ZIP and keep its files together. Direct downloads are unsigned, check them against `SHA256SUMS`.

## Publish

Xtrim clients ship together, independently of Xtrim Pro, under one version and one `vN` tag.

1. Raise the version in [pubspec.yaml](../platforms/ios/pubspec.yaml), write separate English and Chinese notes in `docs/releases/vN.md` and `docs/releases/vN.zh-CN.md` without a download table and push to `main`. Before merging any change, run `sh packages/mac-check.sh` on a Mac. GitHub checks everything else. The release version comes from the mobile manifest. Refresh an app’s lockfile only when its dependencies change.
2. Run `sh packages/mac.sh` on the Mac that holds the Android key. It runs `mac-check.sh`, puts the macOS programs and the iOS app in a draft, starts [Release](../.github/workflows/release.yml), which runs the other checks and adds the other platforms from the same commit, and waits for it.
3. When Release succeeds, it continues with [publish.sh](publish.sh), which signs and uploads the Android packages, generates the [download guide](scripts/downloads.py) from the final draft assets, publishes the release and starts [Package feeds](../.github/workflows/feeds.yml), which signs the six Linux and OpenWrt repositories, installs from them and deploys them to GitHub Pages. Until that succeeds the previous repositories stay online.

After publication, [README downloads](../.github/workflows/downloads.yml) refreshes both homepages and both release guides from the latest stable release. The Mac app link on the homepages always points to the latest Xtrim Pro release.

Nothing is public until `publish.sh` finishes. After a failure:

- **On the Mac, after the draft exists:** delete the draft, then run `mac.sh` again.
- **In Release:** rerun its failed jobs, then run `sh packages/publish.sh RUN`. It refuses a draft of another commit.
- **While signing or uploading:** run `publish.sh` again. It replaces the Android packages.
- **In Package feeds:** the release is public and the previous repositories stay online. Run `gh workflow run feeds.yml -f version=N`.

If a package is missing or has no download label, publication stops with the draft intact. Update the guide when changing package formats or OS requirements.

The v58 tag is reserved for the Mac transition. Use v59 or higher for the next cross-platform release. Mac v57 checks this repository for updates. Mac v58 checks [Xtrim Pro](https://github.com/Zichao-xu/Xtrim-Pro). Keep the [transition DMG](https://github.com/Zichao-xu/Xtrim/releases/download/v58/Xtrim-macOS.dmg) available to users who missed v58 and reserve its filename for the native client.

Pin a tested AXIS commit in [axis.sh](../axis.sh). Xtrim builds its engine, Windows drivers and the optional Apple Silicon extension for Pro from that commit. No AXIS tag or release is required. Always pair the extension with the command line program from the same Xtrim release.

## Signing keys

[keys.sh](keys.sh) created the keys, stored the private halves as secrets of the `github-pages` environment, which only `main` can use, and kept a copy in `~/.local/share/xtrim-keys`. Back that folder up. The public halves in [feeds](feeds) are what devices receive. The publisher checks every signature against them, so a wrong key stops the release.
