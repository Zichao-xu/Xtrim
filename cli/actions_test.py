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

axis = Path(sys.argv[1]).resolve()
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
    send("b", "AXIS  /  Actions")


def change(keys, expected="Done."):
    send(keys, "Type y and press Enter")
    result("y\r", expected)


def run(*args):
    return sp.check_output([axis, *args], text=True, timeout=8).strip()


def service(action):
    change(action + "\x15" + unit + "\r")


with tempfile.TemporaryDirectory() as d:
    root = Path(d)
    os.chdir(root)
    editor = root / "editor"
    editor.write_text('#!/bin/sh\necho "Editor active"\nread answer\ntest "$answer" = ok || exit 1\necho "Table = off" >> "$1"\n')
    editor.chmod(0o700)
    os.environ["EDITOR"] = str(editor)
    unit = "axis-menu-" + str(os.getpid())
    unitfile = Path("/run/systemd/system") / (unit + ".service")
    conf = root / "test profile.conf"
    name = "test profile.conf\r"
    pid, fd = pty.fork()
    if pid == 0:
        fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 100, 0, 0))
        os.execl(axis, "axis", "--no-color")
    installed = False
    try:
        wait_for("m Menu")
        send("m", "AXIS  /  Actions")
        send("\x1b[B", "> v")
        send("\x1b[A", "> s")
        version = run("version")
        assert version.startswith("AXIS ")
        result("V", version)
        result("?", "Post-quantum IP tunnel and Mesh")
        if linux and (axis.parent / "lib/axis-mesh/axis-mesh").is_file():
            result("M", "axis mesh")
            change("Nmember a\r10.77.0.1\r", "10.77.0.1")
            for n in range(1, 4):
                card = run("mesh", "--home", "member " + chr(96+n), "init", f"10.77.0.{n}")
                (root / f"card {n}").write_text(card)

            def enter_secret(password, expected, final=False):
                assert not termios.tcgetattr(fd)[3] & termios.ECHO
                os.write(fd, (password + "\n").encode())
                output = wait_for(expected, result=final)
                assert password.encode() not in output

            def sign(directory, password, first=False, success=True):
                send(f"Sissuer\r{directory}\rcard 1\rcard 2\rcard 3\r\r\r2\r", "Type y and press Enter")
                send("y\r", "New admin passphrase:" if first else "Unlock administrator:")
                if first:
                    enter_secret(password, "Repeat passphrase:")
                enter_secret(password, "Done." if success else "Failed.", final=True)
                send("b", "AXIS  /  Actions")

            sign("group", "menu-fixture", first=True)
            sign("rejected", "incorrect-fixture", success=False)
            assert not (root / "rejected/members.pq").exists()
            sign("unlocked", "menu-fixture")
            result("Cunlocked\r", "3 nodes")
            result("Cgroup\r", "3 nodes")
            send("Lmember b\rgroup\reth0\r10.77.0.1@192.0.2.1\r\r10.77.0.3\r", "Type y and press Enter")
            send("\r", "AXIS  /  Actions")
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
        send("n\r", "AXIS  /  Actions")
        assert before == conf.read_bytes()
        send("x", "Installed service name")
        send("\x1b", "AXIS  /  Actions")
        result("t\x15127.0.0.1\r", "Enter Back")
        send("f" + name, "Type y and press Enter")
        send("y\r", "peer(s)")
        result("\x03", "Enter Back")
        if linux:
            # Limit service changes to a dedicated throwaway VM.
            with unitfile.open("x") as f:
                installed = True
                print(f'[Service]\nExecStart={axis.with_name("axis-tun")} -f "{conf}"', file=f)
            sp.run(["systemctl", "daemon-reload"], check=True)
            service("u")
            time.sleep(.5)
            assert sp.call(["systemctl", "is-active", "--quiet", unit]) == 0
            service("r")
            time.sleep(.5)
            result("l\x15" + unit + "\r", "axis-tun:")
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
