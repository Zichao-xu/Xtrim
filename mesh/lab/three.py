# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Run the packaged native client in isolated Linux namespaces."""
import os
import subprocess as sp
import sys
import tempfile
from contextlib import ExitStack
from pathlib import Path

# Isolated lab: no public discovery services unless a case sets its own fixtures.
os.environ.setdefault("AXIS_INVITE_STUN", "")
os.environ.setdefault("AXIS_HINT_MQTT", "")

modes = (["--scale"], ["--exit"], ["--managed"], ["--managed-v6"], ["--managed-offline"],
         ["--restart"], ["--private-routes"], ["--private-intro"])
trial = sys.argv[3] if len(sys.argv) == 4 and sys.argv[2] == "--discovery" else None
if not __debug__ or (not trial and sys.argv[2:] not in modes):
    raise SystemExit("Run python3 lab/three.py PATH_TO_AXIS_MESH " + "|".join(m[0] for m in modes))
axis = Path(sys.argv[1]).resolve(strict=True)
prefix = f"mesh{os.getpid()}"
# Format 7 capacity: AXIS_KIF_PEERS remote peers plus the local member.
scale = sys.argv[2] == "--scale"
nodes = ["a", *(str(i) for i in range(2, 102))] if scale else "abc"
ns = {n: prefix + n for n in nodes}
ips = {}  # Filled from each signed roster.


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
    for n in nodes[1:]:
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
    if sys.argv[2:] == ["--private-routes"]:
        from private_routes import exercise
        exercise(axis, tmp, ns, cmd, inside, launch, stop, ping)
        sys.exit(0)
    if trial and trial.startswith("routed-"):
        from discovery import exercise
        exercise(axis, tmp, ns, cmd, inside, launch, stop, ping, trial)
        sys.exit(0)
    # A bridge entirely inside A's isolated namespace. No uplink.
    cmd("ip", "-n", ns["a"], "link", "add", "br0", "type", "bridge")
    interfaces = {"a": "br0"}
    for n in nodes[1:]:
        cmd("ip", "-n", ns["a"], "link", "set", "a"+n, "master", "br0")
        interfaces[n] = n+"a"
    subnet = "172.28.9" if trial or sys.argv[2] == "--private-intro" else "192.0.2"
    for i, (node, dev) in enumerate(interfaces.items(), 1):
        ip = ("ip", "-n", ns[node])
        cmd(*ip, "addr", "add", f"{subnet}.{i}/24", "dev", dev)
        cmd(*ip, "link", "set", dev, "up")
        for family in ("-4", "-6"):
            assert not cmd(*ip, family, "route", "show", "default")
    if trial:
        from discovery import exercise
        exercise(axis, tmp, ns, cmd, inside, launch, stop, ping, trial, subnet)
        sys.exit(0)
    if sys.argv[2:] == ["--private-intro"]:
        from private_routes import introduce
        introduce(axis, tmp, ns, cmd, inside, launch, stop, ping, interfaces, subnet)
        sys.exit(0)
    if scale:
        # A full bridge would need 101 * 100 dynamic ARP entries across
        # namespaces. The shared host table rejected new entries (ENOBUFS).
        # Pin only the disposable veth neighbors, outside that GC budget.
        macs = {n: cmd("ip", "-n", ns[n], "-o", "link", "show", dev).split("link/ether ")[1].split()[0]
                for n, dev in interfaces.items()}
        for n, dev in interfaces.items():
            batch = "".join(f"neigh replace 192.0.2.{i} lladdr {macs[peer]} nud permanent dev {dev}\n"
                            for i, peer in enumerate(ns, 1) if n != peer)
            sp.run(["ip", "-n", ns[n], "-batch", "-"], input=batch, text=True, check=True)
        from managed import scale_test
        scale_test(axis, tmp, ns, inside, launch, ping)
        sys.exit(0)
    if sys.argv[2:] == ["--exit"]:
        from exit_routes import exercise
    elif sys.argv[2:] == ["--restart"]:
        from restart import exercise
    else:
        from managed import exercise
    exercise(axis, tmp, interfaces, ips, ns, cmd, launch, stop, ping)
