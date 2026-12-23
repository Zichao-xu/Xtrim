# AXIS packages

The [release workflow](../.github/workflows/release.yml) packages Linux distributions, including OpenWrt, alongside the portable clients. Merging code into main automatically creates
the next numbered prerelease (for example v7 after v6, package version 7.0.0). Documentation
changes skip publication. Explicit numeric tags are also supported. A stable
release requires manual promotion. The publisher validates every native
package before creating the tag and syncing the repositories.

## Windows

Check the [first submission](https://github.com/microsoft/winget-pkgs/pull/512185).
Once the community catalog lists AXIS, use PowerShell:

```powershell
winget show --id Zichao-xu.AXIS --exact --source winget
winget install --id Zichao-xu.AXIS --exact --source winget
```

Open a new terminal and run `axis version` and `axis mesh`. Use
`winget upgrade --id Zichao-xu.AXIS --exact --source winget` for updates.
The portable package includes the companion programs for x64 or ARM64.
It does not install a kernel driver.

After publishing a numbered preview, the [WinGet workflow](../.github/workflows/winget.yml)
checks both ZIPs against SHA256SUMS, tests installation on Windows x64 and
opens a community PR per tag after the first listing. While the first PR
is open, submission stops. Retry the latest tag after approval. Microsoft reviews each submission separately.
A failed submission does not block Linux feeds. To retry, run WinGet on main
with the existing tag. Repeated runs reuse the submission.

Maintainers must configure the repository Actions secret `WINGET_TOKEN`
for the [submission fork](https://github.com/Zichao-xu/winget-pkgs) and
upstream PRs. See [token setup](https://github.com/microsoft/winget-create/blob/main/doc/token.md).
Pull requests run validation only.

## Choose a package

| Target | Release filename | Installed commands |
| --- | --- | --- |
| Debian, Ubuntu | `axis_*.deb` | `axis`, `axis mesh` |
| Fedora, RPM | `axis-*.rpm` | `axis`, `axis mesh` |
| Arch | `axis-*.pkg.tar.zst` | `axis`, `axis mesh` |
| Alpine | `axis_*.apk` | `axis`, `axis mesh` |
| OpenWrt opkg | `openwrt-*.ipk` | `axis`, `axis mesh`, `axis gateway` |
| OpenWrt apk v3 | `openwrt-*.apk` | `axis`, `axis mesh`, `axis gateway` |

Use arm64 (aarch64) or amd64 (x86_64) to match the device. The ARM router
target is aarch64_cortex-a53. OpenWrt ships the same Linux terminal, tunnel and
Mesh binaries and adds procd and gateway integration. All packages retain the axis-mesh alias. No Python
runtime is required. Linux needs TUN, procfs and a shell; the packages have no runtime
dependencies. The OpenWrt package uses
`/etc/axis-mesh-pq` for persistent state by default. Check /run and TUN on the
target and follow the [enrollment guide](../mesh/native/README.md).

## Signed package repositories

[AXIS package repositories](https://zichao-xu.github.io/AXIS/) follow
the highest published numeric release, including prereleases. Remove any
legacy Python preview feeds before switching. Direct GitHub downloads are
unsigned. Check SHA256SUMS for those files.

As root, with wget and CA certificates installed, review and run the
[setup script](https://zichao-xu.github.io/AXIS/setup.sh) once per device.
It checks the public key digest, adds the source and refreshes the index. On Arch the install command refreshes the index and upgrades the system together.

```sh
wget -O /tmp/axis-setup.sh https://zichao-xu.github.io/AXIS/setup.sh && sh /tmp/axis-setup.sh
```

| System | Architecture | Install | Upgrade |
| --- | --- | --- | --- |
| Debian or Ubuntu | amd64, arm64 | `apt install axis` | `apt update && apt install --only-upgrade axis` |
| Fedora and compatible RPM systems | x86_64, aarch64 | `dnf install axis` | `dnf upgrade axis` |
| RPM systems with yum | x86_64, aarch64 | `yum install axis` | `yum update axis` |
| Arch Linux | x86_64, aarch64 | `pacman -Syu axis` | `pacman -Syu` |
| Alpine Linux | x86_64, aarch64 | `apk add axis` | `apk update && apk upgrade axis` |
| OpenWrt opkg | x86_64, aarch64_cortex-a53 | `opkg install axis` | `opkg update && opkg upgrade axis` |
| OpenWrt apk | x86_64, aarch64_cortex-a53 | `apk add axis` | `apk update && apk upgrade axis` |

The [publisher](../.github/workflows/release.yml) runs after release creation.
It reuses all native assets, verifies checksums, signs the repositories and checks
all signatures and [public key digests](feeds/keys.sha256) before one Pages
deployment. Package signatures use each system's native format. AXIS session
authentication is independent. No signing tools or Python are added to clients.

If publication fails, rerun failed jobs in Actions. The previous snapshot
stays available until deployment. Run the release workflow on main with `sync_only` enabled to refresh the current release without publishing a new version. Keep AXIS_APT_SECRET,
AXIS_OPKG_SECRET and AXIS_APK_SECRET in the github-pages environment.
Alpine uses APK v2 packages. OpenWrt uses a separate APK v3 repository.
Before release creation the full package inventory must match the publisher.
Adding a package type requires updating both the builder and the publisher.

## Checks and local builds

The [read-only CI check](../.github/workflows/packages.yml) repackages
a pinned published release when packaging changes. It tests the Debian amd64
install, pairing and removal. OpenWrt APK checks use disposable roots. They cannot validate real routers.

On a disposable Ubuntu builder with sudo, place the two Linux ZIPs,
two Mesh tarballs and SHA256SUMS from a single approved release together.
From that directory run `bash /path/to/AXIS/packages/scripts/release.sh TAG`
with the matching tag. Output goes to a fresh native directory. The runner verifies pinned nFPM and Alpine tool archives before use.

With Python 3.10+, nFPM 2.45.2, apk-tools 3, Bash, dpkg-deb, bsdtar,
strings and sha256sum already installed, run `make packages RELEASE_DIR=/input`
as root from AXIS for a local build. Supply the same four files and a
manifest for the input directory. packages/VERSION is the local default.
Release tags always override it.

## Offline signing

Use scripts/build.py with the default output directory and provide
`--keys /secure/directory` with rpm.asc and axis.rsa plus an independently
approved Mesh manifest via `--manifest`. Verify the Linux ZIPs independently
before signing. Set AXIS_SIGNING_DIR to the directory containing the signing
keys and gnupg keyring and AXIS_FEED_URL to the intended HTTPS feed root.
Run `python3 packages/scripts/index.py` to stage four feeds locally using
GnuPG, createrepo_c, OpenSSL, apk-tools 3, tar and zstd.

## macOS ARM64 engine updates

The [engine feed](https://zichao-xu.github.io/AXIS/engine-darwin-arm64.txt)
tracks the numeric preview channel. Each snapshot signs the asset name,
release tag, wire version, driver interface and SHA-256 digest with the
repository RSA key. The first line including LF is the signed message.
The second line is its base64 RSA PKCS#1 v1.5 SHA-256 signature.

Hosts can embed the [C update client](../app/engineupdate) and a baseline
engine. Give the client a private, service-owned directory. Check on startup
and periodically. Start the staged binary at a connection boundary and
confirm readiness and status before accepting it. Failed startup retries
the previous compatible engine. Never change the driver or peer configuration
from this feed. Bump the engine contract for incompatible configuration,
readiness or status changes and update the signer and clients together.
