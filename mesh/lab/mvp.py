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

    def start(n, resume=False):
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
            "up",
            devices[n],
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
