"""Two NATs and an isolated transit router for format 7 invitations."""

import os
import subprocess as sp
import sys
import tempfile
import time
from contextlib import ExitStack
from pathlib import Path

# Isolated lab: no public discovery services unless a case sets its own fixtures.
os.environ.setdefault("AXIS_INVITE_STUN", "")
os.environ.setdefault("AXIS_HINT_MQTT", "")

modes = (["--invite-nat"], ["--invite-remap"], ["--invite-hints"])
if not __debug__ or len(sys.argv) != 3 or sys.argv[2:] not in modes:
    raise SystemExit("Run as root: wan.py PATH_TO_AXIS_MESH --invite-nat|--invite-remap|--invite-hints")
hint_test = sys.argv[2] == "--invite-hints"
remap = sys.argv[2] == "--invite-remap"
app = Path(sys.argv[1]).resolve(strict=True)
ns = {k: f"wm{os.getpid()}{k}" for k in "ahbrs"}


def cmd(*args):
    return sp.check_output(args, text=True, timeout=12).strip()


def inside(n, *args):
    return ("ip", "netns", "exec", ns[n], *args)


def ip(n, *args):
    return cmd("ip", "-n", ns[n], *args)


def pair(a, b, ip1, ip2):
    cmd("ip", "link", "add", a + b, "netns", ns[a], "type", "veth", "peer", b + a, "netns", ns[b])
    for n, name, addr in ((a, a + b, ip1), (b, b + a, ip2)):
        ip(n, "addr", "add", addr + "/24", "dev", name)
        ip(n, "link", "set", name, "up")


def nft(n, *args):
    return cmd(*inside(n, "nft", *args))


def stop(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(6)
        except sp.TimeoutExpired:
            proc.kill()
            proc.wait()
            raise


def launch(n, name, *args):
    with (root / name).open("w") as log:
        proc = sp.Popen(inside(n, *args), stdout=log, stderr=sp.STDOUT)
    stack.callback(stop, proc)
    return proc


def wait(predicate, timeout=15):
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        if predicate():
            return
        time.sleep(0.1)
    for log in root.glob("*.log"):
        print(log.name, log.read_text()[-700:])
    raise TimeoutError("WAN checkpoint")


with ExitStack() as stack:
    os.umask(0o077)
    root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
    Path("/run/axis").mkdir(exist_ok=True)
    for node, space in ns.items():
        cmd("ip", "netns", "add", space)
        stack.callback(cmd, "ip", "netns", "del", space)
        ip(node, "link", "set", "lo", "up")
        (root / (node + "-run")).mkdir()
        if node in "rhs":
            cmd(*inside(node, "sysctl", "-qw", "net.ipv4.ip_forward=1"))
    for i, (node, router, net) in enumerate([("a", "r", "192.0.2"), ("b", "s", "198.51.100")], 1):
        # This isolated transit network has no physical device, upstream or internet route.
        pair(node, router, f"10.0.{i}.2", f"10.0.{i}.1")
        pair(router, "h", net + ".2", net + ".1")
        ip(node, "route", "add", "default", "via", f"10.0.{i}.1")
        ip(router, "route", "add", "default", "via", net + ".1")
        nft(router, "add", "table", "ip", "nat")
        # Drop unsolicited packets to the gateway itself as well as forwarded traffic.
        nft(router, "add", "chain", "ip", "nat", "input", "{ type filter hook input priority filter; policy drop; }")
        nft(router, "add", "chain", "ip", "nat", "post", "{ type nat hook postrouting priority srcnat; }")
        if remap:
            # Randomize TCP too. A port-preserving simultaneous open would
            # mask the relay fallback under endpoint-dependent UDP mapping.
            nft(router, "add", "rule", "ip", "nat", "post", "oifname", router + "h",
                "meta", "l4proto", "tcp", "masquerade", "fully-random")
            # A deterministic endpoint-dependent mapping in the isolated guest.
            nft(router, "add", "rule", "ip", "nat", "post", "oifname", router + "h",
                "udp", "dport", "42421", "masquerade", "to", ":50001")
            nft(router, "add", "rule", "ip", "nat", "post", "oifname", router + "h",
                "meta", "l4proto", "udp", "masquerade", "to", ":50002")
        nft(router, "add", "rule", "ip", "nat", "post", "oifname", router + "h", "masquerade")
        nft(router, "add", "chain", "ip", "nat", "forward", "{ type filter hook forward priority filter; policy drop; }")
        nft(router, "add", "rule", "ip", "nat", "forward", "iifname", router + node, "accept")
        nft(router, "add", "rule", "ip", "nat", "forward", "ct", "state", "established,related", "accept")
    from invite_nat import exercise
    exercise(app, root, inside, launch, stop, wait, remap, hint_test)
