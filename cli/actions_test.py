# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Exercise menu actions through a controlling PTY on a disposable Mac/Linux host."""
import fcntl
import os
from pathlib import Path
import pty
import select
import signal
import struct
import subprocess as sp
import sys
import tempfile
import termios
import time

xtrim = Path(sys.argv[1]).resolve()
linux = sys.platform == "linux"
assert os.getuid() == 0 and (linux or sys.platform == "darwin")


def wait_for(text, timeout=8, result=False):
    buf = b""
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if select.select([fd], [], [], .2)[0]:
            buf += os.read(fd, 65536)
            if text.encode() in buf and (not result or b"Enter Back" in buf):
                return buf
    raise AssertionError(f"Timed out waiting for {text!r} after {len(buf)} bytes")


def send(keys, expected):
    os.write(fd, keys.encode())
    wait_for(expected)


def result(keys, expected):
    os.write(fd, keys.encode())
    output = wait_for(expected, result=True)
    assert b"Failed" not in output, expected
    send("b", "Xtrim  /  Actions")


def change(keys, expected="Done."):
    send(keys, "Type y and press Enter")
    result("y\r", expected)


def run(*args):
    return sp.check_output([xtrim, *args], text=True, timeout=8).strip()


def service(action):
    change(action + "\x15" + unit + "\r")


with tempfile.TemporaryDirectory() as d:
    root = Path(d)
    os.chdir(root)
    editor = root / "editor"
    editor.write_text('#!/bin/sh\necho "Editor active"\nread answer\ntest "$answer" = ok || exit 1\necho "Table = off" >> "$1"\n')
    editor.chmod(0o700)
    os.environ["EDITOR"] = str(editor)
    unit = "xtrim-menu-" + str(os.getpid())
    unitfile = Path("/run/systemd/system") / (unit + ".service")
    conf = root / "test profile.conf"
    name = "test profile.conf\r"
    pid, fd = pty.fork()
    if pid == 0:
        fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 100, 0, 0))
        os.execl(xtrim, "xtrim", "--no-color")
    installed = False
    try:
        wait_for("m Menu")
        send("m", "Xtrim  /  Actions")
        send("\x1b[B", "> v")
        send("\x1b[A", "> s")
        version = run("version")
        assert version.startswith("Xtrim ")
        result("V", version)
        result("?", "Post-quantum IP tunnel and Mesh")
        if linux:
            result("M", "xtrim mesh")
            # Format 7 is formed by create, invite and join; the menu verifies an exported roster.
            sp.run([xtrim, "mesh", "--home", "issuer", "create", "group"], input="menu-fixture\n",
                   text=True, check=True, capture_output=True, timeout=20)
            result("Cgroup\r", "1 nodes")
        change("gkey file\r", "Enter Back")
        key = run("pubkey", "key file")
        result("ykey file\r", key)
        change("Gshared key\r")
        assert len((root / "shared key").read_text().strip()) == 64
        change("I" + name, "Enter Back")
        result("c" + name, "[hidden]")
        send("e" + name, "Type y and press Enter")
        send("y\r", "Editor active")
        result("ok\n", "Done.")
        assert "Table = off" in conf.read_text()
        result("Fkey file.pub\r",run("fingerprint","key file.pub"))
        change("P"+name+"key file.pub\rtest pair\r")
        add = "a" + name + "key file.pub\rtest pair\r192.0.2.2/32\r127.0.0.1:51820\r"
        change(add, "Configuration updated")
        before = conf.read_bytes()
        remove = "z" + name + "\x15" + key + "\r"
        send(remove, "Type y and press Enter")
        send("n\r", "Xtrim  /  Actions")
        assert before == conf.read_bytes()
        send("x", "Installed service name")
        send("\x1b", "Xtrim  /  Actions")
        result("t\x15127.0.0.1\r", "Enter Back")
        send("f" + name, "Type y and press Enter")
        send("y\r", "peer(s)")
        result("\x03", "Enter Back")
        if linux:
            # Limit service changes to a dedicated throwaway VM.
            with unitfile.open("x") as f:
                installed = True
                print(f'[Service]\nExecStart={xtrim} axis -f "{conf}"', file=f)
            sp.run(["systemctl", "daemon-reload"], check=True)
            service("u")
            time.sleep(.5)
            assert sp.call(["systemctl", "is-active", "--quiet", unit]) == 0
            service("r")
            time.sleep(.5)
            result("l\x15" + unit + "\r", "axis:")
            for hotkey, wanted in [("s","handshake"), ("v", "Public key"), ("o", "handshake"),
                                    ("p","handshake"), ("i","axis0"), ("n","local UDP source"),
                                    ("d","Local status reachable")]:
                result(hotkey + "\x15axis0\r", wanted)
            result("h\x15" + key + "\r\x15axis0\r", "Public key")
            result("Js\x15axis0\r", '"peers"')
            send("Jw\x15axis0\r", "handshake")
            result("\x03", "Enter Back")
            service("x")
            assert sp.call(["systemctl", "is-active", "--quiet", unit]) != 0
        change(remove, "Configuration updated")
        assert key not in conf.read_text()
        send("b", "m Menu")
        send("q", "\x1b[?1049l")
        assert os.waitpid(pid, 0)[1] == 0
        pid = None
        print("Menu actions passed", sys.platform)
    finally:
        if pid:
            try:
                os.killpg(pid, signal.SIGKILL)
                os.waitpid(pid, 0)
            except ProcessLookupError:
                pass
        os.close(fd)
        if installed:
            sp.run(["systemctl", "stop", unit])
            unitfile.unlink()
            sp.run(["systemctl", "daemon-reload"])
