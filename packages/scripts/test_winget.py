import hashlib
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import winget


class WinGetTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.out = self.root / "manifest"

    def bundle(self, omit=None):
        with (self.root / "SHA256SUMS").open("w") as sums:
            for cpu in ("amd64", "arm64"):
                path = self.root / f"axis-windows-{cpu}.zip"
                with zipfile.ZipFile(path, "w") as archive:
                    for name in ("axis.exe", "axis-tun.exe", "axis-mesh.exe", "wintun.dll"):
                        if (cpu, name) != omit:
                            archive.writestr(f"{path.stem}/{name}", b"fixture")
                print(hashlib.sha256(path.read_bytes()).hexdigest(), path.name, file=sums)

    def test_manifest(self):
        self.bundle()
        winget.stage("v23", self.root, self.out)
        self.assertEqual(len(list(self.out.glob("*.yaml"))), 3)
        locale = next(self.out.glob("*.locale.en-US.yaml")).read_text()
        self.assertIn("PrivacyUrl: https://github.com/Zichao-xu/AXIS/blob/main/PRIVACY.md", locale)
        self.assertIn("test-signed driver", locale)
        installer = next(self.out.glob("*.installer.yaml")).read_text()
        self.assertIn("ArchiveBinariesDependOnPath: true", installer)
        for arch in ("x64", "arm64"):
            self.assertIn("Architecture: " + arch, installer)

    def test_missing_companion(self):
        self.bundle(("arm64", "axis-mesh.exe"))
        with self.assertRaises(KeyError):
            winget.stage("v23", self.root, self.out)

    def test_bad_hash(self):
        self.bundle()
        (self.root / "axis-windows-amd64.zip").write_bytes(b"broken")
        with self.assertRaisesRegex(ValueError, "checksum"):
            winget.stage("v23", self.root, self.out)

    @patch("winget.api")
    def test_no_duplicate(self, api):
        api.return_value = [dict(state="open", html_url="existing")]
        winget.submit("v23", self.out)
        api.assert_called_once()

    @patch("winget.subprocess.check_output")
    @patch("winget.api", return_value=[])
    def test_pending_first_listing(self, api, search):
        search.return_value = '{"items":[{"title":"New package: Zichao-xu.AXIS version 27","html_url":"pending"}]}'
        with self.assertRaisesRegex(ValueError, "pending"):
            winget.submit("v28", self.out)
        api.assert_called_once()
