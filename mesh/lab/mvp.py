"""Exercise the shipped CLI with private namespaces created by three.py."""

import json
import os
import time
from pathlib import Path


def exercise(binary, tmp, devices, ips, ns, cmd, launch, stop, ping):
    # Optional reference node for cross-implementation wire tests.
    reference = Path(os.environ.get("AXIS_MESH_REFERENCE", binary)).resolve()
    cards = []
    bundle = tmp / "network"
    for n in "abc":
        card = tmp / (n + ".json")
        cli = reference if n == "c" else binary
        card.write_text(cmd(cli, "--home", tmp / n, "init", ips[n]))
        assert set(json.loads(card.read_text())) == {"key", "address", "pq"}
        cards.append(card)
    cmd(binary, "--home", tmp / "signer", "sign", bundle, *cards)
    running = {}

    def start(n, resume=False, args=None):
        running[n] = launch(
            n,
            n + ".log",
            "unshare",
            "--mount",
            "--propagation",
            "private",
            "sh",
            "-ec",
            'mount --bind "$1" /run/axis; shift; exec "$@"',
            "mesh",
            tmp / (n + "-run"),
            reference if n == "c" else binary,
            "--home",
            tmp / n,
            *(args or ("connect", "--lan", devices[n])),
            *(() if resume else (bundle,)),
        )

    def test(a, b):
        deadline = time.monotonic() + 14
        while time.monotonic() < deadline:
            for node in (a, b):
                assert running[node].poll() is None, (tmp / (node + ".log")).read_text()
            if (
                not (tmp / (a + "-run") / "axis0.sock").exists()
                or not (tmp / (b + "-run") / "axis0.sock").exists()
            ):
                time.sleep(0.1)
                continue
            if ping(a, a, b) == 0 and ping(b, b, a) == 0:
                print(a, b, "passed", flush=True)
                return
            time.sleep(0.2)
        raise AssertionError([(tmp / (node + ".log")).read_text() for node in (a, b)])

    start("a")
    time.sleep(3)
    start("b")
    test("a", "b")
    start("c")
    test("c", "a")
    test("b", "c")
    stop(running["c"])
    test("a", "b")
    start("c", True)
    time.sleep(4)
    test("a", "c")
    test("b", "c")
    cmd("ip", "-n", ns["c"], "addr", "del", "192.0.2.3/24", "dev", devices["c"])
    time.sleep(2)
    cmd("ip", "-n", ns["c"], "addr", "add", "192.0.2.8/24", "dev", devices["c"])
    test("a", "c")
    test("b", "c")
    for n, proc in running.items():
        stop(proc)
        assert not cmd("ip", "-n", ns[n], "route", "show", "proto", "static")
        assert not list((tmp / (n + "-run")).glob("*.sock"))

    # A LAN-only peer and a peer also looking for an offline seed must
    # exchange real tunnel traffic, including nonzero data lanes.
    start("b", True, ("connect", "--seed", ips["a"] + "@192.0.2.1", "--lan", devices["b"]))
    start("c", True)
    test("b", "c")
    for n in "bc":
        stop(running[n])
    if reference != binary:
        return
    # Only ordinary member cards. A also serves as a volunteer seed.
    seed = ("connect", "--seed", ips["a"] + "@192.0.2.1")
    start("a", True, ("connect", "--assist", "192.0.2.1", "--check-udp"))
    for n in "bc":
        start(n, True, (*seed, "--relay-only"))
    test("a", "b")
    test("b", "c")
    for n in "bc":
        stop(running[n])
    for n in "bc":
        # The first seed address is deliberately offline.
        start(n, True, ("connect", "--seed", ips["a"] + "@192.0.2.9", *seed[1:], "--check-udp"))
    test("a", "c")
    test("b", "c")
    for n, peer in (("b", "c"), ("c", "b")):
        log = tmp / (n + ".log")
        deadline = time.monotonic() + 10
        while ips[peer] + " IPv4" not in log.read_text() or "outbound and return confirmed" not in log.read_text():
            assert time.monotonic() < deadline, log.read_text()
            time.sleep(0.1)
    stop(running["a"])
    time.sleep(2)
    test("b", "c")
    for n in "bc":
        stop(running[n])
    # Cold start with an unreachable seed and simultaneous trusted LAN.
    for n in "bc":
        start(n, True, (*seed, "--lan", devices[n]))
    test("b", "c")
    for n in "bc":
        stop(running[n])
