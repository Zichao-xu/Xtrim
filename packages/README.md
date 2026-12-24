# Packages

The programs `xtrim`, `xtrim-mesh` and the engine `axis` ship as one bundle per platform and as native Linux and OpenWrt packages. They are part of the one Xtrim release that covers every platform.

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

macOS and Windows: unpack the release ZIP and keep its files together. Direct downloads are unsigned, check them against `SHA256SUMS`.

## Publish

Every platform ships together, under one version and one `vN` tag.

1. Raise the version in [project.yml](../platforms/macos/project.yml) and [pubspec.yaml](../platforms/ios/pubspec.yaml), write `docs/releases/vN.md` and push to `main`. The README check compares them.
2. Start [Release](../.github/workflows/release.yml). It runs every check, builds all platforms from that commit and collects them in a draft.
3. Run `sh packages/publish.sh` on the Mac that holds the Android key. It signs the Android packages, publishes the release and starts [Package feeds](../.github/workflows/feeds.yml), which signs the six Linux and OpenWrt repositories, installs from them and deploys them to GitHub Pages. Until that succeeds the previous repositories stay online.

The release must stay the latest one and contain `Xtrim-macOS.dmg`: the Mac app looks for updates there.

To move to a newer AXIS, change `rev` and its tag in `axis.sh` and the checksum in [engine.sh](scripts/engine.sh).

## Signing keys

[keys.sh](keys.sh) created the keys, stored the private halves as secrets of the `github-pages` environment, which only `main` can use, and kept a copy in `~/.local/share/xtrim-keys`. Back that folder up. The public halves in [feeds](feeds) are what devices receive. The publisher checks every signature against them, so a wrong key stops the release.

## Not switched yet

- **WinGet:** `scripts/winget.py` and the open submission still describe the AXIS client.
- **Engine updates:** `scripts/engine-feed.sh` and [cli/engineupdate](../cli/engineupdate) still use the AXIS feed, which stays at v29. New releases carry their engine.
