# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Xtrim #45. In an empty Linux mount and network namespace:
python3 -B mesh/lab/discovery.py /absolute/path/to/xtrim [only-member routed-member ...]
Each row gets a new signed group. External services are private lab fixtures only.
"""
import json
import os
import subprocess as sp
import sys
import time
from pathlib import Path

from managed import Managed
from private_fallback import LEASE

LAB = Path(__file__).resolve().parent
CHANNELS = ("memory", "lan", "member", "service")
CASES = {"all": set(CHANNELS), "none": set()}
CASES.update({"without-"+key: set(CHANNELS)-{key} for key in CHANNELS})
CASES.update({"only-"+key: {key} for key in CHANNELS})
CASES.update({"routed-none": set(), "routed-member": {"member"}})
CASES.update({"silent-"+node: {"service"} for node in "bc"})
CASES["late-service"] = {"service"}


def exercise(binary, root, ns, cmd, inside, launch, stop, ping, trial, subnet=None):
    enabled = CASES[trial]
    silent = trial[-1] if trial.startswith("silent-") else None
    routed = subnet is None
    nets = {"b": "172.28.8", "c": "172.28.9"} if routed else dict.fromkeys("bc", subnet)
    os.environ.update(AXIS_INVITE_STUN="", AXIS_HINT_MQTT="", AXIS_MESH_IPV4_ONLY="1",
                      AXIS_MESH_USER="configured")
    live = {}

    def ip(n, *args):
        return cmd("ip", "-n", ns[n], *args)

    def wait(test):
        end = time.monotonic() + 2*LEASE
        while True:
            for n, p in live.items():
                assert p.poll() is None, f"{trial}: {n} stopped"
            if test():
                return
            if time.monotonic() > end:
                raise TimeoutError(f"{trial}: {phase}")
            time.sleep(.1)

    def both(ips):
        return all(not ping(n, n, other, ips) for n, other in ("bc", "cb"))

    def move():
        # Neither old destination may reveal the other side's new source.
        for n in "bc":
            ip(n, "addr", "flush", "dev", n+"a", "scope", "global")
        for i, n in enumerate("bc", 12):
            ip(n, "addr", "add", f"{nets[n]}.{i}/24", "dev", n+"a")
            if routed:
                ip(n, "route", "replace", "default", "via", nets[n]+".1")

    if routed:
        # The ordinary member A is also the IP router. Stopping the program
        # leaves routing intact. Both signed /24 prefixes stay unchanged.
        for i, n in enumerate("bc", 2):
            ip("a", "addr", "add", nets[n]+".1/24", "dev", "a"+n)
            ip(n, "addr", "add", f"{nets[n]}.{i}/24", "dev", n+"a")
            ip(n, "route", "add", "default", "via", nets[n]+".1")
        ip("a", "route", "add", "default", "dev", "ab")
        cmd(*inside("a", "sysctl", "-qw", "net.ipv4.ip_forward=1"))

    phase = "prime all three pairs"
    mesh = Managed(binary, root, inside, launch, wait)
    mesh.run("a", "create", root/"net", data="fixture\n")
    live["a"] = mesh.tunnel("a", "connect")
    wait(lambda: "Signed peer routes ready" in mesh.log("a"))
    for n in "bc":
        live[n] = mesh.enroll(n, "a")
    wait(lambda: all(len(mesh.members(n)) == 3 for n in "abc"))
    ips = {n: mesh.address(n) for n in "abc"}
    wait(lambda: both(ips) and all(not ping(n, n, "a", ips) for n in "bc"))
    if not routed or "member" not in enabled:
        stop(live.pop("a"))
    if "memory" in enabled:
        # Populate last-paths through genuine peer traffic, not a fabricated record.
        phase = "learn new addresses before restart"
        move()
        wait(lambda: both(ips))
    if not routed:
        for n in "bc":
            stop(live.pop(n))
        for n in "abc":
            cache = root/n/"last-paths"
            if n != "a" and "memory" in enabled:
                assert cache.is_file()
            else:
                cache.unlink(missing_ok=True)
        if "memory" not in enabled:
            move()

    # Eliminate alternate listeners and remove the LAN channel on demand.
    for n in "abc":
        def nft(*args):
            cmd(*inside(n, "nft", *args))
        nft("add", "table", "ip", "discovery")
        nft("add", "chain", "ip", "discovery", "out", "{ type filter hook output priority filter; }")
        if n == silent:
            nft("add", "rule", "ip", "discovery", "out", "udp", "dport", "3478", "counter", "drop")
        if trial == "late-service" and n == "c":
            # Delay C's only usable address until the third observation.
            nft("add", "rule", "ip", "discovery", "out", "udp", "dport", "3478",
                "numgen", "inc", "mod", "3", "<", "2", "counter", "drop")
        for field in ("sport", "dport"):
            nft("add", "rule", "ip", "discovery", "out", "tcp", field, "42421", "drop")
        for net in set(nets.values()):
            nft("add", "rule", "ip", "discovery", "out", "ip", "daddr", net+".255",
                "udp", "dport", "42421", "counter", "accept" if "lan" in enabled else "drop")
    if routed:
        move()
        started = time.monotonic()
    phase = "physical reachability after simultaneous move"
    physical = {n: f"{nets[n]}.{i}" for i, n in enumerate("bc", 12)}
    wait(lambda: both(physical))
    if not routed and "member" in enabled:
        live["a"] = mesh.tunnel("a", "connect")
        wait(lambda: "Signed peer routes ready" in mesh.log("a"))
    if "service" in enabled:
        host = subnet+".1"
        live["observer"] = launch("a", "observer.log", sys.executable, LAB/"observer.py", host, "3478")
        live["broker"] = launch("a", "broker.log", sys.executable, LAB/"hint_broker.py", host)
        wait(lambda: "ready" in mesh.log("broker"))
        os.environ.update(AXIS_INVITE_STUN=host+":3478", AXIS_HINT_MQTT=host+":1883")
    if not routed:
        started = time.monotonic()
        if trial == "late-service":
            # B has no observer. It may be an older binary which takes
            # the first authenticated answer even if it has no address.
            live["c"] = mesh.tunnel("c", "connect")
            wait(lambda: mesh.log("c").count("Encrypted address channel ready") == 2)
            os.environ["AXIS_INVITE_STUN"] = ""
            prior = Path(os.environ.get("XTRIM_PREVIOUS", binary)).resolve(strict=True)
            live["b"] = Managed(prior, root, inside, launch, wait).tunnel("b", "connect")
        else:
            for n in "bc":
                live[n] = mesh.tunnel(n, "connect")
        phase = "restart with stale roster"
        wait(lambda: all("Signed peer routes ready" in mesh.log(n) for n in "bc"))
    if not enabled:
        # A failed setup or a dead process never counts as a negative control.
        end = time.monotonic() + 2*LEASE
        while time.monotonic() < end:
            for n, other in ("bc", "cb"):
                assert live[n].poll() is None and ping(n, n, other, ips) == 1, trial
        assert both(physical)
        print(f"{trial}: underlay reachable; neither member reached the other in two leases", flush=True)
        return
    if "member" in enabled:
        phase = "both members reaching A"
        wait(lambda: all(not ping(n, n, "a", ips) for n in "bc"))
    phase = "both directions over Mesh"
    wait(lambda: both(ips))
    elapsed = time.monotonic() - started
    if trial == "late-service":
        assert physical["b"]+" " not in mesh.log("observer")
        assert physical["c"]+" " in mesh.log("observer")
        assert "Authenticated address hint received" in mesh.log("b")
        assert "STUN 0 responses" not in mesh.log("c")
        assert mesh.log("broker").count("hint") >= 2
    if trial == "only-service":
        assert "hint" in mesh.log("broker") and all(
            f"{subnet}.{i} " in mesh.log("observer") for i in (12, 13))
        assert any("Authenticated address hint received" in mesh.log(n) for n in "bc")
    if silent:
        other = "b" if silent == "c" else "c"
        table = json.loads(cmd(*inside(silent, "nft", "-j", "list", "chain", "ip", "discovery", "out")))
        drops = next(e["counter"]["packets"] for r in table["nftables"]
                     for e in r.get("rule", {}).get("expr", ()) if "counter" in e)
        assert drops and physical[silent]+" " not in mesh.log("observer")
        assert physical[other]+" " in mesh.log("observer") and "hint" in mesh.log("broker")
        log = mesh.log(silent)
        assert "Authenticated address hint received" in log
        # Require an authenticated remote hint before the observer timeout.
        # Compare event order in one process, not a wall-clock threshold.
        print(trial, "observer drops", drops, "both reachable", round(elapsed, 3), flush=True)
        assert "STUN 0 responses" not in log.split("Authenticated address hint received")[0], log[-1200:]
    if trial == "only-lan":
        def broadcasts(n):
            table = json.loads(cmd(*inside(n, "nft", "-j", "list", "chain", "ip", "discovery", "out")))
            return sum(e["counter"]["packets"] for row in table["nftables"]
                       for e in row.get("rule", {}).get("expr", []) if "counter" in e)
        assert broadcasts("b") + broadcasts("c") > 0
    # Remove the helper and private services. Require actual direct TCP and UDP.
    for name in ("a", "broker", "observer"):
        if name in live:
            stop(live.pop(name))
    phase = "independent application traffic"
    live["server"] = launch("c", "server.log", sys.executable, LAB/"traffic.py", "server", ips["b"], ips["c"])
    wait(lambda: "ready" in mesh.log("server"))
    live["tcp"] = launch("b", "tcp.log", sys.executable, LAB/"traffic.py", "client", ips["b"], ips["c"])
    for n, other in ("bc", "cb"):
        live["udp"+n] = launch(n, "udp"+n+".log", sys.executable, "-B", LAB/"private_fallback.py",
                               "--echo", ips[n], ips[other])
    wait(lambda: all(len(mesh.log(k).splitlines()) >= 5 for k in ("tcp", "udpb", "udpc")))
    assert both(ips) and all("member relay received ciphertext" not in mesh.log(n) for n in "bc")
    print(f"{trial}: both reachable by {elapsed:.3f}s, TCP and bidirectional UDP after removal", flush=True)


if __name__ == "__main__":
    if len(sys.argv) < 2 or not __debug__ or os.geteuid() or any(
            os.readlink(f"/proc/self/ns/{k}") == os.readlink(f"/proc/1/ns/{k}") for k in ("net", "mnt")):
        raise SystemExit(__doc__)
    rows = sys.argv[2:] or list(CASES)
    if set(rows)-CASES.keys():
        raise SystemExit("Cases: " + " ".join(CASES))
    failed = []
    for row in rows:
        print("Testing", row, flush=True)
        result = sp.run([sys.executable, "-B", LAB/"three.py", sys.argv[1], "--discovery", row])
        if result.returncode:
            failed.append(row)
    print(f"Discovery: {len(rows)-len(failed)}/{len(rows)} passed; failed: {failed or 'none'}")
    sys.exit(bool(failed))
