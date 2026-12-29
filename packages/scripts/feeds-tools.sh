#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Tools for signing and testing the feeds on a disposable Ubuntu machine.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
sudo apt-get update -qq
sudo apt-get install -y --no-install-recommends rpm createrepo-c zstd pacman-package-manager dnf
work=$(mktemp -d)
mkdir "$work/bin"
source "$src/apk-tool.sh"
sh "$src/usign.sh" "$work/bin/usign"
sudo install -m 755 "$work/bin/apk" "$work/bin/usign" /usr/local/bin/
