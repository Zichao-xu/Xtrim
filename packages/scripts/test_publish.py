# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Run the real publish.sh against a pretend GitHub: whatever goes wrong, nothing becomes public."""
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
VERSION = subprocess.check_output(["sh", ROOT / "packages/version.sh"], text=True).strip()
CERT = re.search(r"cert=(\w+)", (ROOT / "packages/publish.sh").read_text())[1]
NAMES = [n.replace("62.0.0", VERSION + ".0.0") for n in re.findall(
    r"/releases/download/v62/([^)]*)\)", (ROOT / "docs/releases/v62.md").read_text()) if n != "SHA256SUMS"]
NAMES.append("Xtrim-Source.tar.gz")
if int(VERSION) >= 69:
    NAMES.extend(f"Xtrim-Windows-{arch}-Setup.exe" for arch in ("amd64", "arm64", "universal"))
PHONE = ["app-release", "app-arm64-v8a-release", "app-x86_64-release"]

GH = r'''
import json, os, shutil, sys
from pathlib import Path
home, a = Path(os.environ["PRETEND"]), sys.argv[1:]
assets, state = home / "assets", json.loads((home / "state").read_text())
after = lambda flag: a[a.index(flag) + 1]
if a[:2] == ["run", "view"]: print(state["run"])
elif a[:2] == ["run", "download"]: shutil.copytree(home / "phone", after("-D"))
elif a[:2] == ["release", "download"]: shutil.copytree(assets, after("-D"))
elif a[:2] == ["release", "upload"]:
    for i, f in enumerate(x for x in a[3:] if Path(x).is_file()):
        if state.get("cut") == i: sys.exit("connection lost")
        shutil.copy(f, assets)
elif a[:2] == ["release", "view"]:
    if "isDraft,targetCommitish" in a: print(str(state["draft"]).lower(), state["commit"])
    else: print(json.dumps(dict(tagName=a[2], body="Notes", assets=[
        dict(name=f.name, size=f.stat().st_size, state="uploaded") for f in assets.iterdir()])))
elif a[:2] == ["release", "edit"]:
    assert "--draft=false" in a
    state["draft"] = False
    state["notes"] = Path(after("--notes-file")).read_text()
elif a[:2] == ["workflow", "run"]: state["feeds"] = a[2:]
else: sys.exit(f"unexpected gh {a}")
(home / "state").write_text(json.dumps(state))
'''
SIGNER = r'''
import os, shutil, sys
a = sys.argv[1:]
if a[0] == "sign":
    if os.environ.get("NO_KEY"): sys.exit("wrong password")
    shutil.copy(a[-1], a[a.index("--out") + 1])
else: print("Signer #1 certificate SHA-256 digest:", os.environ["CERT"])
'''


class Publish(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)
        tools = self.home / "sdk/build-tools/1"
        for d in (tools, self.home / "bin", self.home / "assets", self.home / "phone"):
            d.mkdir(parents=True)
        for path, code in ((self.home / "bin/gh", GH), (tools / "apksigner", SIGNER),
                           (tools / "aapt", "import os; print(\"package: versionCode='%s' \" % os.environ['APK'])")):
            path.write_text(f"#!{sys.executable}\n{code}")
            path.chmod(0o755)
        for name in PHONE:
            (self.home / f"phone/{name}.apk").write_text(name)
        self.state(draft=True, commit="c1", run="c1")
        sums = ""
        for name in NAMES:
            if not name.startswith("Xtrim-Android"):
                (self.home / "assets" / name).write_text(name)
                sums += f"{hashlib.sha256(name.encode()).hexdigest()}  {name}\n"
        (self.home / "assets/SHA256SUMS").write_text(sums)

    def state(self, **change):
        file = self.home / "state"
        file.write_text(json.dumps({**(json.loads(file.read_text()) if file.exists() else {}), **change}))

    def publish(self, **env):
        r = subprocess.run(["sh", ROOT / "packages/publish.sh", "1"], capture_output=True, text=True, env={
            **os.environ, "PATH": f"{self.home / 'bin'}:{os.environ['PATH']}", "PRETEND": str(self.home), "JAVA_HOME": "/",
            "ANDROID_HOME": str(self.home / "sdk"), "CERT": CERT, "APK": VERSION, **env})
        return r.returncode == 0, json.loads((self.home / "state").read_text()), r.stderr

    def refused(self, **env):
        ok, state, _ = self.publish(**env)
        self.assertFalse(ok)
        self.assertTrue(state["draft"])
        self.assertNotIn("feeds", state)

    def published(self):
        ok, state, err = self.publish()
        self.assertTrue(ok, err)
        self.assertFalse(state["draft"])
        self.assertIn(f"version={VERSION}", state["feeds"])
        rows = dict(reversed(l.split()) for l in (self.home / "assets/SHA256SUMS").read_text().splitlines())
        self.assertEqual(set(rows), set(NAMES))
        for name, digest in rows.items():
            self.assertEqual(digest, hashlib.sha256((self.home / "assets" / name).read_bytes()).hexdigest())
            self.assertIn(f"/{name})", state["notes"])

    def test_complete(self):
        self.published()

    def test_missing_package(self):
        sums = self.home / "assets/SHA256SUMS"
        rows = sums.read_text()
        (self.home / "assets/Xtrim-iOS.ipa").unlink()
        self.refused()  # still listed
        sums.write_text("".join(row + "\n" for row in rows.splitlines() if not row.endswith(" Xtrim-iOS.ipa")))
        self.refused()  # test_downloads.py covers every other name

    def test_changed_file(self):
        (self.home / "assets/Xtrim-iOS.ipa").write_text("other")
        self.refused()

    def test_other_commit(self):
        self.state(run="c2")
        self.refused()

    def test_android_version_and_signature(self):
        self.refused(APK="1")
        self.refused(CERT="00")
        self.refused(NO_KEY="1")
        self.published()

    def test_interrupted_upload(self):
        for sent in range(4):
            self.state(cut=sent)
            self.refused()
        self.state(cut=None)
        self.published()


if __name__ == "__main__":
    unittest.main()
