# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Offline CLI and engine pairing checks. No driver or privileges required."""
from pathlib import Path
import subprocess
import sys
import tempfile

xtrim = Path(sys.argv[1]).resolve()
engine = (xtrim, "axis")
checks = 0


def run(*args, binary=(xtrim,), reject=False):
    global checks
    p = subprocess.run([*binary, *args], capture_output=True, text=True, timeout=10)
    assert (p.returncode > 0 if reject else p.returncode == 0), (args[0], p.returncode, p.stderr)
    checks += 1
    return p.stdout.strip()


def flip(s, i):
    return s[:i] + ("0" if s[i] != "0" else "1") + s[i+1:]


with tempfile.TemporaryDirectory(prefix="xtrim pair ") as tmp:
    d = Path(tmp)
    a, b, c, pair, bad = [d / n for n in ("a.conf", "b.conf", "c.conf", "link", "bad")]
    ac, bc, cc = [d / (x.name + ".pub") for x in (a, b, c)]
    ka, kb, kc = [run("init", f) for f in (a, b, c)]
    assert ka == run("pubkey", a)
    bad.touch(mode=0o600)
    bad.write_text(flip(a.read_text(), a.read_text().index(" = ") + 3))
    run("pubkey", bad, reject=True)
    assert run("genkey", d / "key") == run("pubkey", d / "key")
    run("init", a, reject=True)
    secret = d / "secret"
    run("genpsk", secret)
    saved = secret.read_bytes()
    run("genpsk", secret, reject=True)
    assert saved == secret.read_bytes() and len(saved.strip()) == 64
    assert all(f.stat().st_mode & 0o077 == 0 for f in d.iterdir())
    pin = run("fingerprint", bc)
    assert len(pin) == 64 and pin != kb
    run("pair", a, ac, pair, reject=True)
    run("pair", a, bc, pair)
    run("pair", a, bc, pair, reject=True)
    add = ("peer", "add", a, bc, pair, "192.0.2.2/32")
    original = a.read_bytes()
    for card in (bc.read_text()[:-5], flip(bc.read_text(), 2), bc.read_text() + "a"):
        bad.write_text(card)
        run("fingerprint", bad, reject=True)
        run("pair", a, bad, d / "invalid", reject=True)
        assert not (d / "invalid").exists()
    for record in (pair.read_text()[:-5], flip(pair.read_text(), 11000), flip(pair.read_text(), 2),
                   flip(pair.read_text(), len(pair.read_text()) - 2)):
        bad.write_text(record)
        run(*add[:4], bad, add[-1], reject=True)
    run("peer", "add", a, cc, pair, add[-1], reject=True)
    run("peer", "add", c, bc, pair, add[-1], reject=True)
    assert a.read_bytes() == original
    run(*add)
    run("peer", "add", b, ac, pair, "192.0.2.1/32")
    for f in (a, b):
        run("check", f, binary=engine)
    good = a.read_text()
    run(*add, reject=True)
    assert a.read_text() == good
    preview = run("config", a)
    assert pin in preview and "[hidden]" in preview and good.split(" = ")[1][:64] not in preview
    line = next(x for x in good.splitlines() if x.startswith("PQPeer"))
    for altered in (good.replace(pin, "0"*64), good.replace(kb, kc), good.replace(line, line[:-1]),
                    good.replace(line, flip(line, len(line)-1)), good.replace(line, ""),
                    good.replace(line, "PresharedKey = " + "1"*64), good + line + "\n",
                    good.replace(original.decode(), c.read_text()),
                    "[Interface]\nPrivateKey = " + "1"*64 + "\n[Peer]\nPublicKey = " + kb + "\n"):
        bad.write_text(altered)
        run("check", bad, binary=engine, reject=True)
    run("up", "-f", bad, reject=True)
    run("-k", a, "-K", kb, binary=engine, reject=True)
    run("pair", c, ac, d / "other")
    run("peer", "add", a, cc, d / "other", "192.0.2.3/32")
    run("check", a, binary=engine)
    run("peer", "remove", a, kb)
    run("check", a, binary=engine)
    assert kb not in a.read_text() and kc in a.read_text()
    print(checks, "pairing checks passed")
