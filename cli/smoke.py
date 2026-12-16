"""Run as root on macOS with a sibling axis-tun. No routes or persistent services."""
import fcntl
import json
import os
import pathlib
import pty
import select
import socket
import struct
import subprocess as sp
import sys
import tempfile
import termios
import time

axis = pathlib.Path(sys.argv[1]).resolve()
assert sys.platform == "darwin" and os.getuid() == 0

def call(*args):
    return sp.check_output([axis, *args], text=True, timeout=6).strip()

def screen(*args):
    master, slave = pty.openpty()
    before = termios.tcgetattr(slave)
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 14, 84, 0, 0))
    proc = sp.Popen([axis, *args], stdin=slave, stdout=slave, stderr=slave)
    try:
        for key, want in [(b"", b"Handshake"), (b"\r", b"Public key"), (b"p", b"Paths  /"),
                          (b"b", b"Interface"), (b"r", b"Received"), (b"q", b"\x1b[?1049l")]:
            os.write(master, key)
            buf = b""
            end = time.monotonic()+4
            while want not in buf and time.monotonic()<end:
                if select.select([master], [], [], .25)[0]:
                    buf += os.read(master, 8192)
            assert want in buf, buf
        code = proc.wait(timeout=3)
        # Darwin may set PENDIN when switching back to canonical mode.
        # Exercise the next input line before comparing terminal settings.
        os.write(master, b"restored\n")
        assert select.select([slave], [], [], 2)[0]
        assert os.read(slave, 64) == b"restored\n"
        after = termios.tcgetattr(slave)
        if code or before != after:
            if select.select([master], [], [], .1)[0]:
                buf += os.read(master, 8192)
            raise AssertionError((code, before, after, buf[-500:]))
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        os.close(master)
        os.close(slave)

with tempfile.TemporaryDirectory() as d:
    testkey = pathlib.Path(d)/"test.key"
    pub = call("genkey",testkey)
    assert pub == call("pubkey",testkey) == sp.check_output([axis.with_name("axis-tun"), "pubkey", testkey], text=True).strip()
    assert testkey.stat().st_mode & 0o777 == 0o600
    psk = pathlib.Path(d)/"test.psk"
    call("genpsk",psk)
    files = [pathlib.Path(d)/f"node{i}.conf" for i in range(2)]
    keys = [call("init", f) for f in files]
    pair = pathlib.Path(d)/"pair"
    call("pair", files[0], str(files[1])+".pub", pair)
    sockets = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in files]
    for s in sockets:
        s.bind(("127.0.0.1", 0))
    ports = [s.getsockname()[1] for s in sockets]
    for s in sockets:
        s.close()
    procs = []
    try:
        for i, f in enumerate(files):
            with f.open("a") as out:
                print(f"Table = off\nListenPort = {ports[i]}\nLanes = 1", file=out)
            call("peer","add",f,str(files[1-i])+".pub",pair,f"192.0.2.{2-i}/32",f"127.0.0.1:{ports[1-i]}")
            with f.open("a") as out:
                print("PersistentKeepalive = 1", file=out)
                print("PresharedKey = "+psk.read_text().strip(), file=out)
            preview = call("config", f)
            assert preview.count("[hidden]")==2 and psk.read_text().strip() not in preview
            procs.append(sp.Popen([axis,"up","-f",f]))
        for _ in range(60):
            time.sleep(.2)
            assert all(p.poll() is None for p in procs)
            ts = [t for t in json.loads(call("status","--json")) if t["listen_port"] in ports]
            if len(ts)==2 and all(t["peers"][0]["last_handshake_time_sec"] for t in ts):
                break
        else:
            raise AssertionError(ts)
        for t in ts:
            n = t["interface"]
            k = t["peers"][0]["public_key"]
            assert k in keys and k in call("peer","show",k[:12],n)
            for cmd in ("status","ip","show","paths","doctor","netcheck"):
                assert n in call(cmd,n)
            screen("tui", n)
        screen()
        screen("--no-color")
        master, slave = pty.openpty()
        try:
            for args, stdin, stdout in [
                ([], slave, sp.PIPE), ([], sp.DEVNULL, slave),
                (["status"], slave, slave), (["--json"], slave, slave)
            ]:
                run = sp.run([axis, *args], stdin=stdin, stdout=stdout, timeout=5, check=True)
                data = run.stdout if stdout == sp.PIPE else os.read(master, 65536)
                assert b"\x1b" not in data and n.encode() in data
            assert json.loads(call("--json"))
        finally:
            os.close(master)
            os.close(slave)
        print("Two live handshakes and both interactive consoles passed")
    finally:
        for p in procs:
            if p.poll() is None:
                p.terminate()
        for p in procs:
            p.wait(timeout=6)
