# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Replay a published guide and the release after it."""
import re
import unittest
from pathlib import Path
from downloads import downloads, readme, render


class Downloads(unittest.TestCase):
    notes = (Path(__file__).resolve().parents[2] / "docs/releases/v62.md").read_text()
    assets = re.findall(r"/releases/download/v62/([^)]*)\)", notes)

    def test_published(self):
        self.assertEqual(len(self.assets), 24)
        self.assertEqual(render("v62", self.assets, self.notes.split("\n---\n\n", 1)[1]), self.notes)

    def test_categories(self):
        apps, rest = self.notes.split("## Binaries")
        programs, checks = rest.split("## Checksums")
        self.assertIn("## Apps", apps)
        for name in self.assets:
            section = checks if name == "SHA256SUMS" else apps if name.startswith("Xtrim-") else programs
            self.assertIn("/" + name + ")", section)

    def test_readme(self):
        base = "intro\n<!-- downloads -->old<!-- /downloads -->\nfooter"
        text = readme(base, "v62", self.assets)
        self.assertIn(downloads("v62", self.assets, home=True), text)
        self.assertEqual(readme(text, "v62", self.assets), text)
        self.assertTrue(text.startswith("intro") and text.endswith("footer"))

    def test_homepages_match_generator(self):
        root = Path(__file__).resolve().parents[2]
        for zh, suffix in ((False, ""), (True, ".zh-CN")):
            text = (root / f"README{suffix}.md").read_text()
            tag = re.search(r"\[\*\*(v\d+)\*\*", text)[1]
            notes = (root / f"docs/releases/{tag}.md").read_text()
            names = re.findall(rf"/releases/download/{tag}/([^)]*)\)", notes)
            self.assertEqual(readme(text, tag, names, zh), text)

    def test_languages(self):
        root = Path(__file__).resolve().parents[2]
        cn = (root / "docs/releases/v62.zh-CN.md").read_text()
        self.assertEqual(render("v62", self.assets, cn, True), cn)
        self.assertEqual(render("v62", self.assets, self.notes), self.notes)
        self.assertIn("[English]", cn)
        self.assertIn("[简体中文]", self.notes)
        self.assertCountEqual(re.findall(r"/releases/download/v62/([^)]*)\)", cn), self.assets)
        for file in ("README.md", "docs/releases/v62.md", "packages/README.md", "packages/feeds/index.html"):
            en = (root / file).read_text().replace("简体中文", "")
            self.assertNotRegex(en, r"[一-鿿]")
        self.assertNotIn("## Apps", cn)
        self.assertIn("## 应用下载", cn)

    def test_source_required_from_v65(self):
        names = [n.replace("62.0.0", "65.0.0") for n in self.assets]
        with self.assertRaises(ValueError):
            downloads("v65", names)
        names.append("Xtrim-Source.tar.gz")
        for zh in (False, True):
            self.assertIn("/v65/Xtrim-Source.tar.gz", downloads("v65", names, zh))

    def test_windows_installers(self):
        base = [n.replace("62.0.0", "69.0.0") for n in self.assets] + ["Xtrim-Source.tar.gz"]
        setup = [f"Xtrim-Windows-{a}-Setup.exe" for a in ("amd64", "arm64", "universal")]
        for zh in (False, True):
            text = downloads("v69", base + setup, zh)
            apps = text.split("## 二进制下载" if zh else "## Binaries")[0]
            for name in setup:
                self.assertEqual(apps.count(name), 1)
                with self.assertRaises(ValueError):
                    downloads("v69", base + [v for v in setup if v != name], zh)
            self.assertIn("xtrim-windows-amd64.zip", text)

    def test_next(self):
        names = [n.replace("62.0.0", "63.0.0") for n in self.assets]
        result = render("v63", names, "# Xtrim v63\n\nChanges")
        self.assertCountEqual(re.findall(r"/releases/download/v63/([^)]*)\)", result), names)
        updated = readme("<!-- downloads -->v62<!-- /downloads -->", "v63", names)
        self.assertNotIn("v62", updated)
        self.assertEqual(re.findall(r"\(([^)]*\.dmg)\)", updated), [
            "https://github.com/Zichao-xu/Xtrim-Pro/releases/latest/download/Xtrim-macOS.dmg"])
        self.assertNotIn(".dmg)", result)
        self.assertIn("xtrim-darwin-arm64.zip", result)
        self.assertTrue(result.endswith("Changes"))
        for inventory in (names + ["new.zip"], *([n for n in names if n != gone] for gone in names)):
            with self.assertRaises(ValueError):
                render("v63", inventory, "Changes")


if __name__ == "__main__":
    unittest.main()
