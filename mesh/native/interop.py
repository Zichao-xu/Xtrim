"""Offline native PQ enrollment and rollback checks. No network privileges needed."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

if not __debug__:
    raise SystemExit("Assertions required")

with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    cli = folder / "axis-mesh"
    # The missing axis-tun symlink prevents these tests from opening a tunnel.
    shutil.copy(sys.argv[1], cli)

    def run(*args, error=None):
        p = subprocess.run([cli, *args], cwd=folder, env={"PATH": "/no-tools"},
                           input="fixture\n", capture_output=True, text=True, timeout=10)
        if error:
            assert p.returncode == 1 and error in p.stderr, (args, p.stderr)
        else:
            assert not p.returncode, (args, p.stderr)
        return p.stdout

    cards = []
    for i in range(1, 18):
        args = ("--home", str(i), "init", f"10.77.0.{i}")
        card = folder / f"{i}.json"
        card.write_text(run(*args))
        parsed = json.loads(card.read_text())
        repeated = json.loads(run(*args))
        assert parsed["key"] == repeated["key"]
        assert len(bytes.fromhex(parsed["pq"])) == 1312 + 1184 + 2420
        assert parsed["pq"][:4992] == repeated["pq"][:4992]
        assert (folder / str(i) / "node.pq").stat().st_mode & 0o777 == 0o600
        cards.append(card)
    hub = folder / "hub.card"
    hub.write_text(run("--home", "h", "hub-init", "192.0.2.1,2001:db8::1"))

    def sign(dest, members, version, admin="admin", error=None, extra=()):
        return run("--home", admin, "sign", dest, *members, "--version", str(version),
                   *extra, error=error)

    start = time.monotonic()
    signed = sign("full", cards, 2, extra=("--hub", hub))
    elapsed = time.monotonic() - start
    checked = run("verify", "full")
    assert "17 nodes" in checked and checked.splitlines()[0] == signed.splitlines()[0]
    full = folder / "full/members.pq"
    original = full.read_bytes()
    print(f"17 nodes + hub signed in {elapsed*1000:.1f} ms, {len(original)} bytes")
    for offset in (0, 30, len(original)//2, -2421, -1):
        corrupt = bytearray(original)
        corrupt[offset] ^= 1
        full.write_bytes(corrupt)
        run("verify", "full", error="invalid membership signature")
    full.write_bytes(original)
    invalid = folder / "invalid"
    invalid.write_text(cards[0].read_text().replace("10.77.0.1", "10.77.1.1"))
    sign("bad", [invalid, cards[1]], 1, error="invalid card signature")
    sign("bad", [hub, cards[1]], 1, error="invalid card signature")
    sign("bad", cards[:2], 1, extra=("--hub", cards[0]), error="invalid card signature")
    sign("bad", cards[:2]*2, 1, error="duplicate")
    sign("bad", cards + cards[:1], 1, error="too many")
    sign("bad", cards[:2], 0, error="invalid membership version")
    for addr in ("127.0.0.1", "::", "192.0.2.1,192.0.2.2", "ff02::1"):
        run("--home", "bad", "hub-init", addr, error="reachable address")
    invalid.write_text(run("--home", "overlap", "hub-init", "10.77.0.1"))
    sign("bad", cards[:2], 1, extra=("--hub", invalid), error="overlaps")
    run("--home", "wrong", "hub-init", "192.0.2.1")
    run("--home", "wrong", "hub", "full", error="not in this signed network")
    assert not (folder / "wrong/network").exists()
    run("--home", "1", "connect", "full", "--relay-only", "--stun", "192.0.2.1:3478", error="relay-only")
    run("--home", "1", "connect", "full", "--stun", "127.0.0.1:3478", error="invalid STUN")
    run("--home", "1", "connect", "full", "--turn-file", error="unsupported WAN")
    key = folder / "1/node.pq"
    secret = key.read_bytes()
    damaged = bytearray(secret)
    damaged[32+2560] ^= 1
    key.write_bytes(damaged)
    run("--home", "1", "connect", "full", error="cannot open signed peer keys")
    assert not (folder / "1/network").exists()
    key.write_bytes(secret)
    for i in range(1, 18):
        run("--home", str(i), "enroll", "full")
        assert (folder / str(i) / "network").read_bytes() == original
    for member in ("10.77.0.1", "10.77.0.99"):
        run("--home", "1", "connect", "--seed", member + "@192.0.2.8", error="another signed member")
    run("--home", "1", "connect", "--seed", "10.77.0.2@10.77.0.1", error="overlaps membership")
    run("--home", "1", "connect", "--assist", "127.0.0.1", error="invalid transport address")
    run("--home", "1", "connect", "--check-udp", "--relay-only", error="UDP diagnostics")
    run("--home", "1", "connect", "--check-udp", "--filter-ip", "192.0.2.4", error="listener")
    run("--home", "h", "hub", "full", "--check-udp", "--filter-ip", "192.0.2.1", error="second local")
    run("--home", "1", "connect", "--lan", "eth0", "--relay-only", error="relay-only")
    assert (folder / "1/network").read_bytes() == original
    for dest, version, admin, error in (("old", 1, "admin", "stale"), ("fork", 2, "admin", "conflicting"),
                                         ("other", 3, "different", "administrator changed")):
        sign(dest, cards[:2], version, admin)
        run("--home", "1", "connect", "--lan", "test", dest, error=error)
    sign("revoked", cards[1:3], 3)
    run("--home", "1", "connect", "--lan", "test", "revoked", error="not in this signed network")
    run("--home", "1", "connect", "--lan", "test", error="not in this signed network")
    run("--home", "1", "connect", "full", error="stale")
    (folder / "1/network.db").touch()
    run("--home", "1", "connect", "--lan", "test", error="new private home")
    print("Enrollment, all member envelopes, tampering, pinning and revocation passed")

    run("--home", "creator", "create", "first")
    consent = folder / "creator/allow-internet"
    assert not consent.exists()
    run("--home", "creator", "internet", "on")
    assert consent.read_bytes() == b"yes"
    run("--home", "creator", "internet", "off")
    assert not consent.exists()
    for name, error in (("allow-internet", "invalid file size"),
                        ("allow-mapping", "mapping authorization"), ("allow-turn", "private TURN")):
        local = folder / "creator" / name
        local.write_text("invalid\n")
        local.chmod(0o600)
        run("--home", "creator", "connect", error=error)
        local.unlink()
    vault = folder / "creator/admin.vault"
    assert vault.is_file() and not (folder / "creator/admin.pq").exists()
    run("--home", "another", "recover", vault, "first")
    assert not (folder / "another/node.pq").exists()
    for password in ("", "incorrect\n"):
        result = subprocess.run([cli, "--home", "creator", "invite", "1"], cwd=folder,
                                input=password, text=True, capture_output=True, timeout=5)
        assert result.returncode and "locked" in result.stderr and not result.stdout
    damaged = bytearray(vault.read_bytes())
    damaged[-1] ^= 1
    vault.write_bytes(damaged)
    run("--home", "tampered", "recover", vault, "first", error="locked")
    assert not (folder / "tampered/admin.vault").exists()
    print("Automatic locking, recovery without membership and vault integrity passed")
