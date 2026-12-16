# AXIS packages

The [release workflow](../.github/workflows/release.yml) packages Linux
and OpenWrt alongside the portable clients. Push a numeric version tag
such as `v7` or `v7.1.2` on a commit containing this workflow. It derives
the package version from the tag (7.0.0 or 7.1.2), builds the two Linux
architectures and publishes a GitHub prerelease only after all twelve
package inspections pass. There is no separate package tag or upload.

## Choose a package

| Target | Release filename | Installed commands |
| --- | --- | --- |
| Debian, Ubuntu | `axis_*.deb` | `axis`, `axis mesh` |
| Fedora, RPM | `axis-*.rpm` | `axis`, `axis mesh` |
| Arch | `axis-*.pkg.tar.zst` | `axis`, `axis mesh` |
| Alpine | `axis_*.apk` | `axis`, `axis mesh` |
| OpenWrt opkg | `openwrt-*.ipk` | `axis mesh` |
| OpenWrt apk v3 | `openwrt-*.apk` | `axis mesh` |

Use arm64 (aarch64) or amd64 (x86_64) to match the device. The ARM router
target is aarch64_cortex-a53. OpenWrt uses the small native Mesh client
without the Go terminal. All packages retain the axis-mesh alias. No Python
runtime is required. Linux needs TUN, procfs, a shell and iproute2 (iproute
on RPM, ip-full on OpenWrt). Use `axis mesh --home /etc/axis-mesh-pq` before
each OpenWrt subcommand for persistent state. Check /run and TUN on the
target and follow the [enrollment guide](../mesh/native/README.md).

The GitHub files are unsigned preview packages. Verify checksums before use.
The legacy package feeds still serve the retired Python build. Do not use
them to install this preview. Signed feed promotion is separate.

## Checks and local builds

The [read-only CI check](../.github/workflows/packages.yml) repackages
published v6 inputs when packaging changes. It tests the Debian amd64
install, pairing and removal. OpenWrt APK checks use disposable roots
with a placeholder ip-full dependency. They cannot validate real routers.

On a disposable Ubuntu builder with sudo, place the two Linux ZIPs,
two Mesh tarballs and SHA256SUMS from a single approved release together.
From that directory run `bash /path/to/AXIS/packages/scripts/release.sh v6`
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
GnuPG, createrepo_c, OpenSSL, Docker with Alpine 3.20, tar and zstd.
