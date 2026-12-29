# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Offline format 7 checks: signing, tampering, local policy, roles and vault recovery. No network privileges."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

if not __debug__:
    raise SystemExit("Assertions required")

with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    cli = folder / "xtrim"
    # Without root these tests cannot open a tunnel.
    shutil.copy(sys.argv[1], cli)

    def run(*args, error=None, data="fixture\n"):
        p = subprocess.run([cli, "mesh", *args], cwd=folder, env={"PATH": "/no-tools", "AXIS_INVITE_STUN": "", "AXIS_HINT_MQTT": ""},
                           input=data, capture_output=True, text=True, timeout=10)
        if error:
            assert p.returncode == 1 and error in p.stderr, (args, p.stderr)
        else:
            assert not p.returncode, (args, p.stderr)
        return p.stdout

    run("--home", "creator", "create", "first")
    checked = run("verify", "first")
    assert "1 nodes, version 1" in checked, checked
    signed = folder / "first/members.pq"
    original = signed.read_bytes()
    for offset in (0, 29, len(original) // 2, -2421, -1):
        corrupt = bytearray(original)
        corrupt[offset] ^= 1
        signed.write_bytes(corrupt)
        run("verify", "first", error="invalid membership")
    signed.write_bytes(original)
    for legacy in ("init", "sign", "hub", "hub-init", "enroll", "link"):
        run("--home", "creator", legacy, "x", error="unsupported command")
    for option in ("--lan", "--seed", "--assist", "--via", "--subnet", "--exit-node", "--watch", "--relay-only"):
        run("--home", "creator", "connect", option, "x", error="unsupported")
    run("--home", "creator", "connect", "--stun", "127.0.0.1:3478", error="invalid STUN")
    run("--home", "creator", "connect", "--turn-file", error="incomplete")
    print("Format 7 signature, tampering and removed entry points passed")

    peers = lambda: json.loads(run("--home", "creator", "peers", "--json"))
    me = peers()["members"][0]
    assert peers()["format"] == 7 and me["self"] and not me["exit"] and me["subnet"] == "-"
    for cidr in ("10.0.0.0/8", "192.168.1.1/24", "8.8.8.0/24", "192.168.0.0/15", "172.16.0.0/32x"):
        run("--home", "creator", "set-subnet", me["ip"], cidr, error="subnet" if "/" in cidr else "CIDR")
    run("--home", "creator", "set-subnet", me["ip"], "192.168.1.0/24", data="wrong\n", error="locked")
    run("--home", "creator", "set-subnet", me["ip"], "192.168.1.0/24")
    run("--home", "creator", "set-exit", me["ip"], "127.0.0.1", error="endpoint")
    run("--home", "creator", "set-exit", me["ip"], "192.0.2.1")
    me = peers()["members"][0]
    assert me["exit"] and me["subnet"] == "192.168.1.0/24", me
    run("--home", "creator", "set-subnet", me["ip"], "off")
    run("--home", "creator", "set-exit", me["ip"], "off")
    me = peers()["members"][0]
    assert not me["exit"] and me["subnet"] == "-", me
    run("--home", "creator", "revoke", me["ip"], error="current member")
    print("Signed exit and subnet roles: validation, passphrase, set and withdraw passed")

    choice = folder / "creator/exit-node"
    run("--home", "creator", "exit", "10.0.0.9", error="signed exit")
    assert not choice.exists()
    run("--home", "creator", "set-exit", me["ip"], "192.0.2.1")
    run("--home", "creator", "exit", me["ip"])
    assert choice.read_text() == me["ip"]
    for value in (me["ip"], me["id"], me["id"]):
        run("--home", "creator", "exit", value)
        assert choice.read_text() == value
    run("--home", "creator", "exit", "192.0.2.99", error="signed exit")
    assert choice.read_text() == me["id"]
    run("--home", "creator", "connect", error="select another signed exit")  # never itself
    run("--home", "creator", "exit", "off")
    run("--home", "creator", "exit", "off")
    assert not choice.exists()
    print("Exit choice: only a signed exit, kept locally, cleared with off")

    setting = folder / "creator/no-internet"
    assert not setting.exists()  # public discovery is on by default
    run("--home", "creator", "internet", "off")
    assert setting.read_bytes() == b"no"
    run("--home", "creator", "internet", "on")
    assert not setting.exists()
    for name, error in (("allow-mapping", "mapping authorization"), ("allow-turn", "private TURN")):
        local = folder / "creator" / name
        local.write_text("invalid\n")
        local.chmod(0o600)
        run("--home", "creator", "connect", error=error)
        local.unlink()
    vault = folder / "creator/admin.vault"
    assert vault.is_file()
    run("--home", "another", "recover", vault, "first")
    assert not (folder / "another/node.pq").exists()
    for password in ("", "incorrect\n"):
        result = subprocess.run([cli, "mesh", "--home", "creator", "invite", "1"], cwd=folder,
                                input=password, text=True, capture_output=True, timeout=5)
        assert result.returncode and "locked" in result.stderr and not result.stdout
    damaged = bytearray(vault.read_bytes())
    damaged[-1] ^= 1
    vault.write_bytes(damaged)
    run("--home", "tampered", "recover", vault, "first", error="locked")
    assert not (folder / "tampered/admin.vault").exists()
    print("Local policy files, automatic locking, recovery without membership and vault integrity passed")
