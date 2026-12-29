# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only

"""Check local Flutter dependencies without installing the SDK."""
import re
from pathlib import Path

root = Path(__file__).resolve().parent
ui = root / "ui"
manifests = {p.parent: p.read_text() for p in root.glob("*/pubspec.yaml")}
names = {p: re.search(r"^name: (\w+)", text, re.M)[1] for p, text in manifests.items()}


def check(ok, file, reason):
    if not ok:
        raise SystemExit(f"{file.relative_to(root.parent)}: {reason}")


for package in (ui, root / "ios", root / "macos"):
    manifest = package / "pubspec.yaml"
    expected = [] if package == ui else ["../ui"]
    for file in (manifest,) if package == ui else (manifest, package / "pubspec.lock"):
        paths = re.findall(r"""^[ \t]*path:[ \t]+['"]?([^\s'"]+)""", file.read_text(), re.M)
        check(paths == expected, file, f"expected local dependencies {expected}")
    for file in [*(package / "lib").rglob("*.dart"), *(package / "test").rglob("*.dart")]:
        source = file.read_text()
        for uri in re.findall(r"""^\s*(?:import|export|part)\s+['"]([^'"]+)""", source, re.M):
            if uri.startswith("package:"):
                target = uri[8:].split("/")[0]
                if target in names.values():
                    check(target in (names[ui], names[package]), file, f"dependency on an app via {uri}")
            elif not uri.startswith("dart:"):
                check(package in (file.parent / uri).resolve().parents, file, f"external source {uri}")
        if package == ui:
            for host in ("dart:io", "xtrim/mesh", "xtrim/host", "xtrim/background", "AndroidView(", "UiKitView("):
                check(host not in source, file, f"{host} belongs to the host app")
print("Flutter clients each depend on the shared UI package only within this repository")
