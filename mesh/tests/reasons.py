# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Mesh may leave the kernel path only for a reason the engine lists (AXIS D016)."""
import re
from pathlib import Path

root = Path(__file__).resolve().parents[2]
conf = (root / "axis/core/tools/conf.h").read_text()
known = set(re.findall(r'"([a-z0-9-]+)"', re.search(r"user_reason_name\[\w*\].*?\{(.*?)\};", conf, re.S)[1]))
lan = (root / "mesh/native/lan.c").read_text()
body = re.search(r"static const char \*user_reason\(void\) \{.*?\n\}", lan, re.S)[0] + "".join(re.findall(r"\n\s*userspace = .*", lan))
used = set(re.findall(r'"([a-z0-9-]+)"', body))
if "configured" not in known or not used or used - known:
    raise SystemExit(f"Reasons unknown to the engine: {sorted(used - known)}")
