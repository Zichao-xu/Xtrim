# AXIS distribution

Build from the AXIS repository root. The release workflow packages six
[terminal clients](../app/README.md). Linux ZIPs include the matching
[Mesh client](../mesh/native/README.md) in a private directory. The native
Linux and OpenWrt packages ship just the static Mesh executable, its private
engine link, documentation and notices. They need TUN, procfs, a shell
and iproute2 (iproute on RPM, ip-full on OpenWrt). No Python runtime.

## Local builds

On a disposable Linux builder with root file ownership, install Zig 0.15.2,
Python 3.10+, nFPM 2.45.2, apk-tools 3, Bash, tar, dpkg-deb, bsdtar, strings
and shasum. Run `make packages`. The scripts stage twelve unsigned packages
under packages/dist/VERSION for arm64 and amd64 across Debian, RPM, Arch,
Alpine, OpenWrt IPK and OpenWrt APK v3. Use a fresh output path for each build.
The checks install APK v3 in disposable roots with a placeholder ip-full
package. Test on real routers before release.

To stage the six portable ZIPs with the packages, run the following after
`make mesh`. Supply the ZIPs and their verified release SHA256SUMS in /input/axis.

```sh
python3 packages/scripts/build.py mesh/native/build/pq/packages --axis /input/axis --out packages/dist/combined
packages/scripts/check.sh mesh/native/build/pq/packages packages/dist/combined
```

## OpenWrt

The router targets are aarch64_cortex-a53 and x86_64. Use
`axis-mesh --home /etc/axis-mesh-pq` before each subcommand for persistent
state. Check TUN and /run on the target image. Re-enroll every member and
the hub into fresh homes for Mesh format 4.

## Offline signing

Use the default output directory and provide `--keys /secure/directory`
with rpm.asc and axis.rsa plus `--manifest /approved/MESH.sha256` containing
independently approved Mesh checksums. Set AXIS_SIGNING_DIR to the signing
directory with the existing gnupg keyring and AXIS_FEED_URL to the intended
HTTPS feed root. Run `python3 packages/scripts/index.py` to stage four feeds
in packages/dist/site-VERSION. This needs GnuPG, createrepo_c, OpenSSL, Docker
with Alpine 3.20, tar and zstd. Review signatures and clean installs before
promotion. Sign the release manifest separately. No feed uploads are automatic.

The [legacy site](https://zichao-xu.github.io/AXIS-packages/) still serves
the old Python preview. Its snapshot is excluded from this checkout.
