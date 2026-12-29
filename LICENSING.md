# Xtrim licensing

Starting with v65, Xtrim's own new code, including the client, apps and Mesh, is licensed under the [GNU Affero General Public License version 3 only](LICENSE) (AGPL-3.0-only). Copyright 2026 Xtrim contributors. The program comes without warranty to the extent permitted by law.

Commercial use is permitted. When conveying covered binaries, provide the corresponding source under the license. If you modify the program and the modified version supports remote interaction, section 13 requires a prominent offer of its corresponding source to all users interacting with it over a computer network, free of charge through a standard means of copying software.

Each [release](https://github.com/Zichao-xu/Xtrim/releases) from v65 includes `Xtrim-Source.tar.gz` next to its binaries. Use the archive for the version you run. It contains the product sources and build scripts, the pinned AXIS source, the patch used to build it, and the native dependency archives. See [build and package instructions](packages/README.md).

## Existing grants and dependencies

- Earlier releases retain their original grants. Code previously distributed under [Apache 2.0](LICENSES/Apache-2.0.txt) or the [Mesh MIT license](LICENSES/MIT.txt) remains available under those grants. The v65 changes to the clients, connection management and build system are covered by AGPL-3.0-only.
- The AXIS revision selected by [axis.sh](axis.sh) for v65 was released under MIT with separate file-level notices. It remains under those terms. The application of the [loss-repair patch](patches/README.md) is recorded in the native notices. No Linux kernel module is distributed in the Xtrim packages.
- Third-party code, drivers, assembly and Flutter dependencies retain their respective licenses. See the [native component notice](mesh/native/NOTICE), the individual notices shipped with each platform and the source archive.
- Xtrim Pro is a separate application with its own terms. This release does not include its source or application binary.
