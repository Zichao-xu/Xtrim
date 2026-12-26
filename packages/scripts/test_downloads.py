"""Replay the first published guide and a subsequent release without the legacy DMG."""
import json
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from downloads import downloads, readme, render


class Downloads(unittest.TestCase):
    notes = (Path(__file__).resolve().parents[2] / "docs/releases/v57.md").read_text()
    assets = re.findall(r"/releases/download/v57/([^)]*)\)", notes)

    def test_published(self):
        self.assertEqual(len(self.assets), 24)
        self.assertEqual(render("v57", self.assets, self.notes.split("\n---\n\n", 1)[1]), self.notes)

    def test_categories(self):
        apps, rest = self.notes.split("## Binaries")
        programs, checks = rest.split("## Checksums")
        self.assertIn("## Apps", apps)
        for name in self.assets:
            section = checks if name == "SHA256SUMS" else apps if name.startswith("Xtrim-") else programs
            self.assertIn("/" + name + ")", section)

    def test_readme(self):
        base = "intro\n<!-- downloads -->old<!-- /downloads -->\nfooter"
        text = readme(base, "v57", self.assets)
        self.assertIn(downloads("v57", self.assets, home=True), text)
        self.assertEqual(readme(text, "v57", self.assets), text)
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
        cn = (root / "docs/releases/v57.zh-CN.md").read_text()
        self.assertEqual(render("v57", self.assets, cn, True), cn)
        self.assertEqual(render("v57", self.assets, self.notes), self.notes)
        self.assertIn("[English]", cn)
        self.assertIn("[简体中文]", self.notes)
        self.assertCountEqual(re.findall(r"/releases/download/v57/([^)]*)\)", cn), self.assets)
        for file in ("README.md", "docs/releases/v57.md", "packages/README.md", "packages/feeds/index.html"):
            en = (root / file).read_text().replace("简体中文", "")
            self.assertNotRegex(en, r"[一-鿿]")
        self.assertNotIn("## Apps", cn)
        self.assertIn("## 应用下载", cn)

    def test_mac_transition_preserves_both_homepages(self):
        release = {"tagName": "v58", "assets": [
            {"name": name, "state": "uploaded", "size": 1}
            for name in ("Xtrim-macOS.dmg", "SHA256SUMS")]}
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run([sys.executable, Path(__file__).resolve().with_name("downloads.py"), "--readme"],
                           input=json.dumps(release), text=True, cwd=tmp, check=True)
            self.assertEqual(list(Path(tmp).iterdir()), [])

    def test_pro_driver(self):
        name = "axis-kext-darwin-arm64.zip"
        for zh in (False, True):
            self.assertEqual(downloads("v57", self.assets + [name], zh).count(name), 1)

    def test_next(self):
        names = [n.replace("57.0.0", "58.0.0") for n in self.assets if not n.endswith(".dmg")]
        result = render("v58", names, "# Xtrim v58\n\nChanges")
        self.assertCountEqual(re.findall(r"/releases/download/v58/([^)]*)\)", result), names)
        updated = readme("<!-- downloads -->v57<!-- /downloads -->", "v58", names)
        self.assertNotIn("v57", updated)
        self.assertEqual(re.findall(r"\(([^)]*\.dmg)\)", updated), [
            "https://github.com/Zichao-xu/Xtrim-Pro/releases/latest/download/Xtrim-macOS.dmg"])
        self.assertNotIn(".dmg)", result)
        self.assertIn("xtrim-darwin-arm64.zip", result)
        self.assertTrue(result.endswith("Changes"))
        for inventory in (names + ["new.zip"], [n for n in names if n != "Xtrim-Android.apk"]):
            with self.assertRaises(ValueError):
                render("v58", inventory, "Changes")


if __name__ == "__main__":
    unittest.main()
