# Packages

The programs `xtrim`, `xtrim-mesh` and the engine `axis` ship as one bundle per platform and as native Linux and OpenWrt packages. All files of a release come from one run of [Release programs](../.github/workflows/cli-release.yml).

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

1. Start *Release programs* on `main` with the next version number. The tag is `cli-vN`, the package version `N.0.0`. Mac app releases keep their own `v*` tags.
2. The workflow builds Mesh and the client, adds the engine that AXIS published for the commit pinned in [axis.sh](../axis.sh), tests the Linux bundle, builds twelve packages and creates a prerelease.
3. It then signs the six repositories, installs from them with dnf, rpm, pacman and Alpine's apk, and deploys them to GitHub Pages. Until that succeeds the previous repositories stay online. Rerun failed jobs after a transient failure.

To move to a newer AXIS, change `rev` and its tag in `axis.sh` and the checksum in [engine.sh](scripts/engine.sh).

## Signing keys

[keys.sh](keys.sh) created the keys, stored the private halves as secrets of the `github-pages` environment, which only `main` can use, and kept a copy in `~/.local/share/xtrim-keys`. Back that folder up. The public halves in [feeds](feeds) are what devices receive. The publisher checks every signature against them, so a wrong key stops the release.

## Not switched yet

- **WinGet:** `scripts/winget.py` and the open submission still describe the AXIS client.
- **Engine updates:** `scripts/engine-feed.sh` and [cli/engineupdate](../cli/engineupdate) still use the AXIS feed, which stays at v29. New releases carry their engine.
