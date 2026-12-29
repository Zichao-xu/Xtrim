# Xtrim licensing

Copyright 2026 NERV Systems Lab. Existing grants, third-party copyright and applicable license notices remain in effect. Each file's SPDX declaration and the [REUSE annotations](REUSE.toml) identify its terms. The full license texts are in [LICENSES](LICENSES/).

| Files or component | License for project-owned work | When it applies |
| --- | --- | --- |
| [Connect](mesh/connect/), its standalone tests `mesh/tests/connect.c`, `connect.sh` and `stun-observers.sh` | [GPL-2.0-only](LICENSES/GPL-2.0-only.txt) OR [Apache-2.0](LICENSES/Apache-2.0.txt) | Choose either license for independent reuse. Keep its notices and comply with the chosen license. |
| [Mesh](mesh/native/), including admission, control, invitations and relay functions, [CLI](cli/) and [mobile adapter](mesh/ios/) | [AGPL-3.0-only](LICENSES/AGPL-3.0-only.txt) | Distribution of covered binaries requires corresponding source. Section 13 also applies to modified network software as described below. |
| [Applications and shared UI](platforms/), packaging, documentation, tools and tests unless otherwise marked | AGPL-3.0-only | The complete application is distributed under the AGPL. Platform templates, libraries and other upstream files keep their own terms. |
| AXIS engine and drivers | Terms of the exact revision selected in [axis.sh](axis.sh) | v65 uses the historical MIT-licensed AXIS revision with its file-specific exceptions. The pinned revision and [patch](patches/README.md) are provided in the source archive. |
| Earlier Xtrim and Mesh versions | Their original grants, including [Apache 2.0](mesh/native/notices/Apache-2.0-historical) and [MIT](LICENSES/MIT.txt) | No earlier permission is withdrawn. The new dual license on the reusable Connect library is an additional choice. |

## Combining components

Xtrim builds Connect, Mesh and the command layer into the same program. We use the Apache-2.0 option for Connect in this combination. GPL-2.0-only does not combine with AGPL-3.0-only or Apache-2.0 in one covered work. Selecting a license for Connect does not relicense the rest of Xtrim.

The relay is a role of Xtrim. There is no separate server package. If you modify this program and your modified version supports remote interaction over a network, prominently offer all users interacting with it remotely access to its corresponding source, free of charge, as required by AGPL section 13. Provide the source matching what you run. A link to an unmodified upstream release does not cover your own changes.

[Releases](https://github.com/Zichao-xu/Xtrim/releases) from v65 include `Xtrim-Source.tar.gz` with the program, pinned engine source, native archives, patch and [build instructions](packages/README.md). See [native notices](mesh/native/NOTICE) and the licenses accompanying each bundle. Wintun is an unmodified Windows binary supplied under its separate license for use through the permitted API. Xtrim distributes no Linux kernel module. Xtrim Pro is a separate application under its own terms.

## Commercial licensing

Commercial use and sale are permitted under the applicable licenses. For closed-source integration beyond what the AGPLv3 or GPLv2 terms allow, [contact the project](https://github.com/Zichao-xu/Xtrim/issues) to request separate commercial authorization from the relevant rights holders. Connect's Apache-2.0 option already permits proprietary integration under its terms. No additional authorization is granted here for third-party material.
