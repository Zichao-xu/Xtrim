"""Run the packaged native client in three isolated Linux namespaces."""
import os
import subprocess as sp
import sys
import tempfile
from contextlib import ExitStack
from pathlib import Path

# Isolated lab: no public discovery services unless a case sets its own fixtures.
os.environ.setdefault("AXIS_INVITE_STUN", "")
os.environ.setdefault("AXIS_HINT_MQTT", "")

modes = (["--exit"], ["--managed"], ["--managed-v6"], ["--managed-offline"])
if not __debug__ or len(sys.argv) != 3 or sys.argv[2:] not in modes:
    raise SystemExit("Run python3 lab/three.py PATH_TO_AXIS_MESH --managed|--managed-v6|--managed-offline|--exit")
axis = Path(sys.argv[1]).resolve(strict=True)
prefix = f"mesh{os.getpid()}"
ns = {n: prefix + n for n in "abc"}
ips = {"a": "10.77.0.1", "b": "10.77.0.2", "c": "10.77.0.3", "new": "10.77.0.4"}


def cmd(*args):
    return sp.check_output(args, text=True, timeout=6).strip()


def inside(n, *args):
    return ("ip", "netns", "exec", ns[n], *args)


def stop(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(4)
        except sp.TimeoutExpired:
            proc.kill()
            proc.wait()
            raise


def launch(node, log, *args):
    with (tmp / log).open("w") as out:
        proc = sp.Popen(inside(node, *args), stdout=out, stderr=sp.STDOUT)
    stack.callback(stop, proc)
    return proc


def ping(n, src, dst, addresses=ips):
    return sp.run(
        inside(
            n,
            "ping",
            "-n",
            "-c",
            "1",
            "-W",
            "0.4",
            "-I",
            addresses[src],
            addresses[dst],
        ),
        stdout=sp.DEVNULL,
        check=False,
        timeout=2,
    ).returncode


with ExitStack() as stack:
    tmp = Path(stack.enter_context(tempfile.TemporaryDirectory()))
    Path("/run/axis").mkdir(exist_ok=True)
    for n, space in ns.items():
        (tmp / (n + "-run")).mkdir()
        cmd("ip", "netns", "add", space)
        stack.callback(cmd, "ip", "netns", "del", space)
        cmd("ip", "-n", space, "link", "set", "lo", "up")
    for n in "bc":
        cmd(
            "ip",
            "link",
            "add",
            "a" + n,
            "netns",
            ns["a"],
            "type",
            "veth",
            "peer",
            n + "a",
            "netns",
            ns[n],
        )
        for node, dev in (("a", "a" + n), (n, n + "a")):
            cmd("ip", "-n", ns[node], "link", "set", dev, "up")
    # A bridge entirely inside A's isolated namespace. No uplink.
    cmd("ip", "-n", ns["a"], "link", "add", "br0", "type", "bridge")
    for dev in ("ab", "ac"):
        cmd("ip", "-n", ns["a"], "link", "set", dev, "master", "br0")
    interfaces = {"a": "br0", "b": "ba", "c": "ca"}
    for i, (node, dev) in enumerate(interfaces.items(), 1):
        ip = ("ip", "-n", ns[node])
        cmd(*ip, "addr", "add", f"192.0.2.{i}/24", "dev", dev)
        cmd(*ip, "link", "set", dev, "up")
        for family in ("-4", "-6"):
            assert not cmd(*ip, family, "route", "show", "default")
    if sys.argv[2:] == ["--exit"]:
        from exit_routes import exercise
    else:
        from managed import exercise
    exercise(axis, tmp, interfaces, ips, ns, cmd, launch, stop, ping)
