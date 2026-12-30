# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Xtrim #46. Run in a disposable Linux guest with TUN, iproute2 and nftables:
sudo unshare -m -n --propagation private python3 -B mesh/lab/private_fallback.py ./build/xtrim
Append --expect-blocked for 5c506d0, or --stress 46 for seeded faults on the new binary.
"""
import argparse
import json
import os
import random
import socket
import subprocess as sp
import sys
import tempfile
import time
from contextlib import ExitStack
from collections import deque
from pathlib import Path
from time import monotonic as clock

from managed import Managed

HERE = Path(__file__).resolve()
TRAFFIC = HERE.with_name("traffic.py")
LEASE = 15  # PATH_LEASE_MS, seconds
LAN = {"a": "172.23.45.1", "b": "172.23.45.2"}


def datagrams(src, dst):
    # One fixed application socket in each direction. Each new request has
    # a fresh payload. A delayed or duplicate echo cannot advance the test.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, b"axis0\0")
        s.bind((src, 28001))
        peer = (dst, 28001)
        pending = deque(maxlen=5*LEASE)  # five application requests per second
        while True:
            payload = os.urandom(1024)
            pending.append(payload)
            s.sendto(b"?" + payload, peer)
            end = clock() + .2
            while (left := end-clock()) > 0:
                s.settimeout(left)
                try:
                    msg, sender = s.recvfrom(2048)
                except socket.timeout:
                    break
                assert sender == peer
                if msg.startswith(b"?"):
                    s.sendto(b"!" + msg[1:], peer)
                elif msg.startswith(b"!") and msg[1:] in pending:
                    pending.remove(msg[1:])
                    print(time.monotonic_ns(), flush=True)
                elif not msg.startswith(b"!"):
                    raise ValueError("unexpected UDP record")


def cmd(*args, data=None):
    return sp.check_output(args, input=data, text=True, timeout=10).strip()


def inside(n, *args):
    return "ip", "netns", "exec", n, *args


def gate(mode, admission=False, loss=0):
    # Swap the whole ingress policy atomically in each namespace. Only the
    # veth is filtered, never the inner application or engine loopback.
    for n in LAN:
        rule = f'add rule inet lab wire iifname "{n}0" '
        rules = ["flush chain inet lab wire"]
        if admission:
            rules += [rule + f"tcp {field} 42420 accept" for field in ("sport", "dport")]
        if loss:
            rules += [rule + f"udp dport 42421 numgen inc mod {loss} == 0 counter drop"]
        if mode in ("warm", "ice"):
            rules += [rule + "udp sport 42421 counter drop", rule + "udp dport 42421 counter drop",
                      rule + "udp sport 1024-65535 udp dport 1024-65535 counter accept"]
        if mode == "warm":
            rules += [rule + f"tcp {field} 42421 counter accept" for field in ("sport", "dport")]
        elif mode and mode != "ice":
            fields = ("sport", "dport") if mode == "tcp" else ("dport",)
            rules += [rule + f"{mode} {field} 42421 counter accept" for field in fields]
        rules += [rule + "udp dport 42421 counter drop", rule + "drop"]
        cmd(*inside(n, "nft", "-f", "-"), data="\n".join(rules)+"\n")


def counters(n):
    table = json.loads(cmd(*inside(n, "nft", "-j", "list", "chain", "inet", "lab", "wire")))
    total = {"accept": 0, "drop": 0}
    for row in table["nftables"]:
        expr = row.get("rule", {}).get("expr", [])
        for field in expr:
            if "counter" in field:
                total[next(iter(expr[-1]))] += field["counter"]["packets"]
    return total


def stop(p):
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(5)
        except sp.TimeoutExpired:
            p.kill()
            p.wait()


def run(binary, negative, seed, ice):
    if not __debug__ or os.geteuid() or any(os.readlink(f"/proc/self/ns/{ns}") ==
            os.readlink(f"/proc/1/ns/{ns}") for ns in ("net", "mnt")):
        raise SystemExit("requires root, assertions and private mount and network namespaces")
    assert len(cmd("ip", "-o", "link").splitlines()) == 1 and not cmd("ip", "-4", "route")
    os.umask(0o077)
    os.environ.update(AXIS_HINT_MQTT="", AXIS_INVITE_STUN="", AXIS_MESH_IPV4_ONLY="1",
                      AXIS_MESH_USER="configured", LC_ALL="C")
    cmd("mount", "--make-rprivate", "/")
    cmd("mount", "-t", "tmpfs", "tmpfs", "/run")
    for folder in ("/run/axis", "/run/netns"):
        Path(folder).mkdir()
    live = {}

    def launch(n, name, *args):
        with (root/name).open("w") as log:
            p = sp.Popen(inside(n, *args), stdout=log, stderr=sp.STDOUT)
        stack.callback(stop, p)
        return p

    def wait(check):
        end = clock() + 2*LEASE
        while True:
            for name, p in live.items():
                assert p.poll() is None, (name, mesh.log(name)[-400:])
            if check():
                return
            if clock() > end:
                raise TimeoutError({n: mesh.log(n)[-400:] for n in live})
            time.sleep(.05)

    def flowing(label, loss=False):
        start = clock()
        before = {name: len(mesh.log(name).splitlines()) for name in streams}
        wait(lambda: all(len(mesh.log(k).splitlines()) >= v+5 for k, v in before.items()))
        stats = {n: counters(n) for n in LAN}
        assert all(v["accept"] for v in stats.values()), stats
        if loss:
            assert all(v["drop"] for v in stats.values()), stats
        assert all(set(mesh.handshakes(n)) == {ips[other]} for n, other in ("ab", "ba"))
        counts = {k: len(mesh.log(k).splitlines())-v for k, v in before.items()}
        print(label, "new echoes", counts, "outer", stats, "seconds", round(clock()-start, 3), flush=True)

    with ExitStack() as stack:
        root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        for n in LAN:
            cmd("ip", "netns", "add", n)
            stack.callback(cmd, "ip", "netns", "del", n)
            (root/(n+"-run")).mkdir()
        cmd("ip", "link", "add", "a0", "netns", "a", "type", "veth", "peer", "b0", "netns", "b")
        for n, address in LAN.items():
            for dev in ("lo", n+"0"):
                cmd("ip", "-n", n, "link", "set", dev, "up")
            cmd("ip", "-n", n, "addr", "add", address+"/24", "dev", n+"0")
            assert not cmd("ip", "-n", n, "route", "show", "default")
            cmd(*inside(n, "nft", "-f", "-"), data="add table inet lab\n"
                "add chain inet lab wire { type filter hook input priority filter; policy accept; }\n")
        gate("tcp", admission=True)
        mesh = Managed(binary, root, inside, launch, wait)
        mesh.run("b", "create", root/"net", data="fixture\n")
        options = ("--ice-net", "172.23.45.0/24") if ice else ()
        live["b"] = mesh.tunnel("b", "connect", *options)
        wait(lambda: "Signed peer routes ready" in mesh.log("b"))
        live["a"] = mesh.enroll("a", "b", *options)
        assert "Invitation delivered over TCP" in mesh.log("a")
        wait(lambda: all(len(mesh.members(n)) == 2 for n in LAN))
        ips = {n: mesh.address(n) for n in LAN}
        if negative:
            time.sleep(LEASE)
            for n in LAN:
                assert live[n].poll() is None and not mesh.handshakes(n)
                assert "authenticated pair ready" not in mesh.log(n) and counters(n)["drop"]
            print("Old binary: TCP admission worked but UDP blocking prevented pairing", flush=True)
            gate("udp")
        else:
            wait(lambda: all("TCP direct" in mesh.log(n) and counters(n)["drop"] for n in LAN))
        wait(lambda: all(ips[other] in mesh.handshakes(n) for n, other in ("ab", "ba")))
        gate("udp" if negative else "tcp")
        streams = []
        for n, other in ("ab", "ba"):
            live["server"+other] = launch(other, "server"+other+".log", sys.executable, "-B",
                                         TRAFFIC, "server", ips[n], ips[other])
        wait(lambda: all("ready" in mesh.log("server"+n) for n in LAN))
        for n, other in ("ab", "ba"):
            pair = (ips[n], ips[other])
            for kind, script, role in (("tcp", TRAFFIC, "client"), ("udp", HERE, "--echo")):
                key = kind+n
                streams.append(key)
                live[key] = launch(n, key+".log", sys.executable, "-B", script, role, *pair,
                                   *(("--rekey",) if kind == "tcp" else ()))
        if negative:
            flowing("Old binary: UDP restored")
            return
        flowing("TCP only from first pairing")
        if ice:
            gate("warm")
            wait(lambda: all("ICE selected" in mesh.log(n) for n in LAN))
            gate("ice")
            time.sleep(5)  # outlast TCP's two-notice silent-stream timeout
            flowing("ICE only, no fixed UDP port, TCP, relay or public discovery")
            assert all("ICE received ciphertext" in mesh.log(n) for n in LAN)
            gate("udp")
            flowing("Return to fixed-port UDP")
            return
        for cycle in range(3):
            gate("udp")
            flowing(f"{cycle+1} UDP only")
            gate("tcp")
            flowing(f"{cycle+1} TCP only")
        if seed is not None:
            rng = random.Random(seed)
            period = rng.randint(11, 17)
            gate("udp", loss=period)
            flowing(f"Seed {seed}: drop every {period}th UDP packet", loss=True)
            gate(None)
            time.sleep(rng.uniform(.4, .9))
            assert all(counters(n)["drop"] for n in LAN)
            gate("udp")
            flowing("UDP after both paths were closed")
            for old, new in ((LAN["b"], "172.23.45.3"), ("172.23.45.3", LAN["b"])):
                cmd("ip", "-n", "b", "addr", "del", old+"/24", "dev", "b0")
                cmd("ip", "-n", "b", "addr", "add", new+"/24", "dev", "b0")
                flowing("UDP after change to "+new)
            gate("tcp")
            flowing("TCP after restoring the signed address")


if __name__ == "__main__":
    if sys.argv[1:2] == ["--echo"]:
        datagrams(*sys.argv[2:])
    else:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument("binary", type=Path)
        mode = parser.add_mutually_exclusive_group()
        mode.add_argument("--expect-blocked", action="store_true")
        mode.add_argument("--stress", type=int, metavar="SEED")
        mode.add_argument("--ice", action="store_true")
        args = parser.parse_args()
        run(args.binary.resolve(strict=True), args.expect_blocked, args.stress, args.ice)
