"""Replay the first published guide and a subsequent release without the legacy DMG."""
import re
import unittest
from pathlib import Path
from downloads import readme, render


class Downloads(unittest.TestCase):
    notes = (Path(__file__).resolve().parents[2] / "docs/releases/v57.md").read_text()
    assets = re.findall(r"/releases/download/v57/([^)]*)\)", notes)

    def test_published(self):
        self.assertEqual(len(self.assets), 24)
        self.assertEqual(render("v57", self.assets, self.notes.split("\n---\n\n", 1)[1]), self.notes)

    def test_categories(self):
        apps, rest = self.notes.split("## Binaries · 二进制下载")
        programs, checks = rest.split("## Checksums · 文件校验")
        self.assertIn("## Apps · 应用下载", apps)
        for name in self.assets:
            section = checks if name == "SHA256SUMS" else apps if name.startswith("Xtrim-") else programs
            self.assertIn("/" + name + ")", section)

    def test_readme(self):
        base = "intro\n<!-- downloads -->old<!-- /downloads -->\nfooter"
        text = readme(base, "v57", self.assets)
        self.assertIn(self.notes.split("\n---")[0].split("\n\n", 1)[1], text)
        self.assertEqual(readme(text, "v57", self.assets), text)
        self.assertTrue(text.startswith("intro") and text.endswith("footer"))

    def test_next(self):
        names = [n.replace("57.0.0", "58.0.0") for n in self.assets if not n.endswith(".dmg")]
        result = render("v58", names, "# Xtrim v58\n\nChanges")
        self.assertCountEqual(re.findall(r"/releases/download/v58/([^)]*)\)", result), names)
        updated = readme("<!-- downloads -->v57<!-- /downloads -->", "v58", names)
        self.assertNotIn("v57", updated)
        self.assertNotIn(".dmg)", updated)
        self.assertNotIn(".dmg)", result)
        self.assertIn("xtrim-darwin-arm64.zip", result)
        self.assertTrue(result.endswith("Changes"))
        for inventory in (names + ["new.zip"], [n for n in names if n != "Xtrim-Android.apk"]):
            with self.assertRaises(ValueError):
                render("v58", inventory, "Changes")


if __name__ == "__main__":
    unittest.main()
