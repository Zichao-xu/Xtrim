# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Prevent milestone and technical denominators from drifting apart."""

import re
import unittest
from pathlib import Path


class Checklist(unittest.TestCase):
    def test_status(self):
        root = Path(__file__).resolve().parents[1]
        full = (root / "AUDIT.md").read_text()
        audit = (root / "AUDIT.md").read_text().split("## Per-item status", 1)[1].split("\n## ", 1)[0]
        rows = dict(
            re.findall(
                r"^\| (.*?) \| (implemented|partial|reviewed|missing|unverified) \|",
                audit,
                re.MULTILINE,
            )
        )
        before, after = full.split("## Implementation checklist")
        milestones = re.findall(r"^- \[([ x])\]", before, re.MULTILINE)
        self.assertEqual(len(milestones), 4)
        self.assertEqual(len(rows), 43)
        done = list(rows.values()).count("implemented")
        reviews = list(rows.values()).count("reviewed")
        for label, count, total in (
            ("Project milestones", milestones.count("x"), 4),
            ("Native implementation", done, 39),
            ("Defensive reviews", reviews, 4),
        ):
            self.assertIn(f"| {label} | {count} | {total-count} |", before)
        self.assertIn(f"**{full.count('- [ ]')} open**", before)
        self.assertIn(f"**{done} of 39 native implementation checks**", audit)
        self.assertIn(f"**{reviews} of 4 defensive reviews**", audit)
        items = re.findall(r"^- \[([ x])\] \*\*(.*?)\.\*\*", after, re.MULTILINE)
        self.assertEqual(len(items), 43)
        for mark, title in items:
            name = re.sub(r"\[(.*?)\]\(.*?\)", r"\1", title)
            self.assertEqual(
                mark == "x", rows.pop(name) in {"implemented", "reviewed"}, name
            )
        self.assertFalse(rows)
        self.assertIn(f"**{full.count('- [x]')}/47 checked**", before)
