# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Xtrim #46. Run in a disposable Linux guest with TUN, iproute2 and nftables:
sudo unshare -m -n --propagation private python3 -B mesh/lab/private_fallback.py ./build/xtrim
Append --expect-blocked for 5c506d0, or --stress 46 for seeded faults on the new binary.
Use --shuffle 46 for two permutations of renumbering, loss, blackout and UDP blocking.
Use --mobile-tcp /absolute/path/to/flow-test for PacketFlow dialing a native peer.
Use --turn /tmp/xt46-turn to test TCP -> private TURN only -> fixed-port UDP.
Build the temporary server with the command at the top of turn.c.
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
TURN, TURN_PORT = "172.23.45.3", 3478


def datagrams(src, dst, device="axis0"):
    # One fixed application socket in each direction. Each new request has
    # a fresh payload. A delayed or duplicate echo cannot advance the test.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, device.encode()+b"\0")
        s.bind((src, 28001))
        peer = (dst, 28001)
        pending = deque(maxlen=5*LEASE)  # five application requests per second
        while True:
            payload = time.monotonic_ns().to_bytes(8, "big") + os.urandom(1016)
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
                    print(time.monotonic_ns(), int.from_bytes(msg[1:9], "big"), flush=True)
                elif not msg.startswith(b"!"):
                    raise ValueError("unexpected UDP record")


def cmd(*args, data=None):
    return sp.check_output(args, input=data, text=True, timeout=10).strip()


def inside(n, *args):
    return "ip", "netns", "exec", n, *args


def gate(mode, admission=False, loss=0, addresses=None, turn=False):
    # Swap the whole ingress policy atomically in each namespace. Only the
    # veth is filtered, never the inner application or engine loopback.
    for n in LAN:
        rule = f'add rule inet lab wire iifname "{n}0" '
        rules = ["flush chain inet lab wire"]
        if addresses:
            if mode is None:
                rules.append(rule + "meta l4proto tcp counter drop")
            else:
                other = "b" if n == "a" else "a"
                rules += [rule + f"ip saddr != {addresses[other]} drop",
                          rule + f"ip daddr != {addresses[n]} drop"]
        if admission:
            if mode == "dial":
                rules.append(rule + ("tcp sport 42420 ct direction reply ct state established accept"
                                     if n == "a" else "tcp dport 42420 accept"))
            else:
                rules += [rule + f"tcp {field} 42420 accept" for field in ("sport", "dport")]
        if turn:
            rules.append(rule + f"ip saddr {TURN} udp sport {TURN_PORT} counter accept")
        if loss:
            rules += [rule + f"udp dport 42421 numgen inc mod {loss} == 0 counter drop"]
        if mode in ("warm", "ice"):
            rules += [rule + "udp sport 42421 counter drop", rule + "udp dport 42421 counter drop",
                      rule + "udp sport 1024-65535 udp dport 1024-65535 counter accept"]
        if mode == "warm":
            rules += [rule + f"tcp {field} 42421 counter accept" for field in ("sport", "dport")]
        elif mode == "dial":
            # PacketFlow may start a connection to B. Even an unsolicited
            # SYN from the service port cannot open a path back into A.
            rules.append(rule + ("tcp sport 42421 ct direction reply ct state established counter accept"
                                 if n == "a" else "tcp dport 42421 counter accept"))
        elif mode == "warm-udp":
            rules += [rule + "udp sport 1024-65535 udp dport 1024-65535 counter accept"]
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


def shuffle_plan(seed):
    """Keep an already verified endpoint reachable across renumberings."""
    if seed == "tcp":
        # Neither side has ever exchanged UDP. Move each endpoint while
        # retaining an already paired, unchanged destination at the other.
        return [dict(fault="ip", via="tcp", node=node, address=f"172.23.45.{suffix}")
                for node, suffix in (("a", 21), ("b", 22), ("a", 1), ("b", 2), ("b", 23), ("a", 24))] + [
                    dict(fault="roster",via="tcp"), dict(fault="both-return",via="tcp")]
    rng = random.Random(seed)
    moving = rng.choice("ab")
    modes = ["udp", "tcp"]
    rng.shuffle(modes)
    addresses = rng.sample(range(3, 255), len(modes))
    plan = []
    for net, suffix in zip(modes, addresses):
        events = [
            dict(fault="ip", via=net, node=moving, address=f"172.23.45.{suffix}"),
            dict(fault="outage", via=rng.choice(("udp", "tcp")),
                 seconds=round(rng.uniform(.4, .9), 3)),
            dict(fault="loss", via="udp", period=rng.randint(11, 17)),
            dict(fault="block-udp", via="tcp"),
        ]
        rng.shuffle(events)
        plan.extend(events)
    return plan


def turn_network(stack):
    # H is only a private switch and TURN server, never a Mesh member.
    cmd("ip", "netns", "add", "h")
    stack.callback(cmd, "ip", "netns", "del", "h")
    cmd("ip", "-n", "h", "link", "add", "lan", "type", "bridge")
    for n in LAN:
        cmd("ip", "link", "add", n+"0", "netns", n, "type", "veth", "peer", "h"+n, "netns", "h")
        cmd("ip", "-n", "h", "link", "set", "h"+n, "master", "lan")
        cmd("ip", "-n", "h", "link", "set", "h"+n, "up")
    for dev in ("lo", "lan"):
        cmd("ip", "-n", "h", "link", "set", dev, "up")
    cmd("ip", "-n", "h", "addr", "add", TURN+"/24", "dev", "lan")
    assert not cmd("ip", "-n", "h", "route", "show", "default")
    # The allocated ports can talk to each other over H's loopback only.
    # The listener stays closed to the two clients until TCP carries traffic.
    cmd(*inside("h", "nft", "-f", "-"), data="add table inet turn\n"
        "add chain inet turn inbound { type filter hook input priority filter; policy drop; }\n"
        'add rule inet turn inbound iifname "lo" accept\n')


def allocations(node="h"):
    # The server namespace has no other UDP process. Confirm it closes both
    # relayed sockets, independently of each client's request to release.
    rows = cmd(*inside(node, "cat", "/proc/net/udp")).splitlines()[1:]
    ports = {int(row.split()[1].split(":")[1], 16) for row in rows}
    assert TURN_PORT in ports, "TURN listener exited"
    return ports - {TURN_PORT}


def run(binary, negative, seed, ice, warm_udp, shuffle=None, turn=None, mobile=None):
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
    inspections = 0

    def mobile_sockets():
        # Query inside A. The outer procfs may use different PID numbers
        # when this harness runs in a nested PID namespace.
        nonlocal inspections
        if not mobile or "a" not in live:
            return False
        def endpoint(ip, port):
            raw = int.from_bytes(socket.inet_aton(ip), sys.byteorder)
            return f"{raw:08X}:{port:04X}"
        allowed = endpoint(ips["a"], 28000) if "servera" in live else None
        outgoing = False
        rows = cmd(*inside("a","sh","-ec","cat /proc/net/tcp; "
                           "if test -r /proc/net/tcp6; then cat /proc/net/tcp6; fi"))
        for line in rows.splitlines():
            local, remote, state = line.split()[1:4]
            if state == "0A":
                assert local == allowed, ("unexpected mobile TCP listener", local)
            if state == "01" and remote == endpoint(LAN["b"], 42421):
                assert local.split(":")[0] == endpoint(LAN["a"], 0).split(":")[0]
                outgoing = True
        inspections += 1
        return outgoing

    def verified():
        if mobile:
            return (set(mesh.handshakes("b")) == {ips["a"]} and
                    any(line.startswith("verified ") for line in mesh.log("a").splitlines()))
        return all(set(mesh.handshakes(n)) == {ips[other]} for n, other in ("ab", "ba"))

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
            if mobile:
                mobile_sockets()
            if check():
                return
            if clock() > end:
                raise TimeoutError({n: mesh.log(n)[-400:] for n in live})
            time.sleep(.05)

    def fresh(key, begin):
        # Skip a possibly outstanding TCP echo. UDP records include their original send time.
        times = []
        for line in mesh.log(key).splitlines():
            fields = line.split()
            if len(fields) != (1 if key.startswith("tcp") else 2):
                continue
            if all(f.isdecimal() for f in fields) and int(fields[-1]) >= begin:
                times.append(int(fields[0]))
        return times[1:] if key.startswith("tcp") else times

    def flowing(label, loss=False):
        start = clock()
        before = {name: len(mesh.log(name).splitlines()) for name in streams}
        if turn or mobile:
            begin = time.monotonic_ns()
            offset = len(mesh.log("a"))
            wait(lambda: all(len(fresh(k, begin)) >= 5 for k in streams) and
                 (not mobile or any(line.startswith("verified ") for line in mesh.log("a")[offset:].splitlines())))
        else:
            wait(lambda: all(len(mesh.log(k).splitlines()) >= v+5 for k, v in before.items()))
        stats = {n: counters(n) for n in LAN}
        assert all(v["accept"] for v in stats.values()), stats
        if loss:
            assert all(v["drop"] for v in stats.values()), stats
        assert verified()
        counts = {k: len(mesh.log(k).splitlines())-v for k, v in before.items()}
        print(label, "new echoes", counts, "outer", stats, "seconds", round(clock()-start, 3), flush=True)

    def shuffled(seed):
        plan = shuffle_plan(seed)
        current = LAN.copy()
        print(json.dumps(dict(shuffle=seed, plan=plan)), flush=True)
        via = "tcp"
        for step, event in enumerate(plan, 1):
            fault = event["fault"]
            if seed != "tcp" and via == "tcp" and (fault == "block-udp" or step == 1):
                # Exercise an actual UDP -> TCP transition, not a no-op rule reload.
                gate("udp", addresses=current)
                flowing(f"Seed {seed} before step {step}: UDP verified")
            via = event["via"]
            row = dict(shuffle=seed, step=step, **event)
            print(json.dumps(dict(row, state="starting")), flush=True)
            if fault == "outage":
                gate(None, addresses=current)
                down = clock()
                time.sleep(event["seconds"])
                row["blocked"] = {n: counters(n)["drop"] for n in LAN}
                assert all(row["blocked"].values()), row
            if fault == "ip":
                node = event["node"]
                old, current[node] = current[node], event["address"]
            if fault == "roster":
                # Both primary addresses are stale. Keep the same admissions
                # but change a route without changing either host address.
                subnet = "172.25.189.0/24"
                mesh.run("b","set-subnet",ips["b"],subnet,data="fixture\n")
                wait(lambda: all(any(p["ip"] == ips["b"] and p["subnet"] == subnet
                                     for p in mesh.members(n)) for n in LAN))
            if fault == "both-return":
                gate(None, addresses=current)
                for node in LAN:
                    cmd("ip","-n",node,"addr","del",current[node]+"/24","dev",node+"0")
                current = LAN.copy()
                for node in LAN:
                    cmd("ip","-n",node,"addr","add",current[node]+"/24","dev",node+"0")
            # Filter before renumbering: no old-source stream or unplanned
            # UDP discovery window can make a TCP-only move pass.
            gate(via, loss=event.get("period", 0), addresses=current)
            if fault == "ip":
                cmd("ip", "-n", node, "addr", "del", old+"/24", "dev", node+"0")
                cmd("ip", "-n", node, "addr", "add", current[node]+"/24", "dev", node+"0")
            begin = time.monotonic_ns()
            if fault == "outage":
                row["blocked_s"] = round(clock()-down, 3)
            row.update(addresses=current.copy(), echoes={}, first_fresh_s={})

            def advanced():
                for key in streams:
                    times = fresh(key, begin)
                    row["echoes"][key] = len(times)
                    if times:
                        row["first_fresh_s"][key] = round((times[0]-begin)/1e9, 4)
                return min(row["echoes"].values()) >= 5

            row["state"] = "failed"
            try:
                wait(advanced)
                assert all(set(mesh.handshakes(n)) == {ips[other]} for n, other in ("ab", "ba"))
                row["outer"] = {n: counters(n) for n in LAN}
                assert all(t["accept"] for t in row["outer"].values())
                if fault in ("loss", "block-udp"):
                    assert all(t["drop"] for t in row["outer"].values())
                row["state"] = "passed"
            finally:
                row["elapsed_s"] = round((time.monotonic_ns()-begin)/1e9, 3)
                print(json.dumps(row), flush=True)
        print(json.dumps(dict(shuffle=seed, passed=len(plan), streams=len(streams))), flush=True)

    with ExitStack() as stack:
        root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        for n in LAN:
            cmd("ip", "netns", "add", n)
            stack.callback(cmd, "ip", "netns", "del", n)
            (root/(n+"-run")).mkdir()
        if turn:
            turn_network(stack)
        else:
            cmd("ip", "link", "add", "a0", "netns", "a", "type", "veth", "peer", "b0", "netns", "b")
        for n, address in LAN.items():
            for dev in ("lo", n+"0"):
                cmd("ip", "-n", n, "link", "set", dev, "up")
            cmd("ip", "-n", n, "addr", "add", address+"/24", "dev", n+"0")
            assert not cmd("ip", "-n", n, "route", "show", "default")
            cmd(*inside(n, "nft", "-f", "-"), data="add table inet lab\n"
                "add chain inet lab wire { type filter hook input priority filter; policy accept; }\n")
        tcp_mode = "dial" if mobile else "tcp"
        gate("udp" if warm_udp else tcp_mode, admission=True)
        mesh = Managed(binary, root, inside, launch, wait)
        mesh.run("b", "create", root/"net", data="fixture\n")
        options = ("--ice-net", "172.23.45.0/24") if ice or warm_udp else ()
        if turn:
            credentials = root/"turn.credentials"
            credentials.write_text(f"{TURN} {TURN_PORT} fixture {os.urandom(32).hex()}\n")
            live["turn"] = launch("h", "turn.log", turn, credentials)
            wait(lambda: "ready" in mesh.log("turn"))
            options = ("--ice-net", TURN+"/32", "--turn-file", credentials)
        live["b"] = mesh.tunnel("b", "connect", *options)
        wait(lambda: "Signed peer routes ready" in mesh.log("b"))
        if mobile:
            # No native tunnel or pre-existing pair on A. The ticket goes
            # only to the real PacketFlow host via stdin, never argv or logs.
            (root/"a").mkdir(mode=0o700)
            issuer, ticket = mesh.invite("b", "a")
            live["a"] = launch("a", "a.log", "sh", "-ec", 'exec "$1" "$2" < "$3"',
                               "flow", mobile, root/"a", ticket)
            wait(lambda: "routes " in mesh.log("a"))
            assert issuer.wait(timeout=6) == 0
        else:
            live["a"] = mesh.enroll("a", "b", *options)
        assert "Invitation delivered over TCP" in mesh.log("a")
        wait(lambda: all(len(mesh.members(n)) == 2 for n in LAN))
        ips = {n: mesh.address(n) for n in LAN}
        if mobile:
            assert "routes "+ips["a"]+" "+ips["b"] in mesh.log("a")
            cmd("ip", "-n", "a", "addr", "add", ips["a"]+"/32", "dev", "flow0")
            cmd("ip", "-n", "a", "link", "set", "flow0", "mtu", "1420", "up")
            cmd("ip", "-n", "a", "route", "add", ips["b"]+"/32", "dev", "flow0")
        if warm_udp:
            gate("warm-udp")
        elif negative:
            time.sleep(LEASE)
            for n in LAN:
                assert live[n].poll() is None and not mesh.handshakes(n)
                assert "authenticated pair ready" not in mesh.log(n) and counters(n)["drop"]
            print("Old binary: TCP admission worked but UDP blocking prevented pairing", flush=True)
            gate("udp")
        else:
            wait(lambda: all("TCP direct" in mesh.log(n) and counters(n)["drop"] for n in LAN))
        wait(verified)
        if mobile:
            assert mobile_sockets(), "no outbound transport from PacketFlow to B"
        gate("warm-udp" if warm_udp else "udp" if negative else tcp_mode)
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
                extra = ("--rekey",) if kind == "tcp" else ("flow0",) if mobile and n == "a" else ()
                live[key] = launch(n, key+".log", sys.executable, "-B", script, role, *pair, *extra)
        if negative:
            flowing("Old binary: UDP restored")
            return
        flowing("UDP only before handoff" if warm_udp else "TCP only from first pairing")
        if mobile:
            assert mobile_sockets()
            gate("udp")
            flowing("PacketFlow over fixed UDP only")
            wait(lambda: not mobile_sockets())
            before = {n: len(mesh.log(n)) for n in LAN}
            gate("dial")
            wait(lambda: mobile_sockets() and all("TCP direct" in mesh.log(n)[before[n]:] for n in LAN))
            flowing("PacketFlow dialed B again after losing UDP", loss=True)
            assert mobile_sockets()
            print(f"PacketFlow outbound TCP verified twice; no external listener in {inspections} samples",
                  flush=True)
            return
        if turn:
            assert not allocations()
            gate("tcp", turn=True)
            cmd(*inside("h", "nft", "add", "rule", "inet", "turn", "inbound",
                        "udp", "dport", str(TURN_PORT), "accept"))
            wait(lambda: all("ICE selected TURN" in mesh.log(n) for n in LAN))
            assert len(allocations()) == len(LAN)
            gate(None, turn=True)
            time.sleep(5)  # outlast TCP's two-notice silent-stream timeout
            flowing("Only private TURN, no direct TCP or UDP")
            assert all("ICE received ciphertext relay to relay" in mesh.log(n) for n in LAN)
            before = {n: len(mesh.log(n)) for n in LAN}
            gate("udp", turn=True)
            wait(lambda: all(all(text in mesh.log(n)[before[n]:] for text in
                                ("TURN release requested", "ICE released")) for n in LAN))
            wait(lambda: not allocations())
            gate("udp", addresses=LAN)
            flowing("Both allocations released; only fixed-port UDP")
            return
        if shuffle is not None:
            shuffled(shuffle)
            return
        if ice or warm_udp:
            if not warm_udp:
                gate("warm")
            wait(lambda: all("ICE selected" in mesh.log(n) for n in LAN))
            if warm_udp:
                assert all("TCP direct" not in mesh.log(n) for n in LAN)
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
                if new != LAN["b"]:
                    gate("tcp")
                    flowing("TCP on freshly verified address absent from roster")
                    gate("udp")
                    flowing("UDP on that same new address")
            # The larger identity normally listens. An unrelated service
            # already on that port must keep it, including through recovery.
            ids = {n: next(x["id"] for x in mesh.members(n) if x["self"]) for n in LAN}
            owner = max(ids, key=ids.get)
            live["occupied"] = launch(owner, "occupied.log", sys.executable, "-B", "-c", """
import signal, socket, sys
with socket.socket() as s:
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((sys.argv[1], 42421))
    s.listen()
    print("ready", flush=True)
    signal.pause()
""", LAN[owner])
            wait(lambda: "ready" in mesh.log("occupied"))
            gate("tcp")
            flowing("Reverse TCP while the preferred listener port is occupied on "+owner)
            assert live["occupied"].poll() is None


if __name__ == "__main__":
    if sys.argv[1:2] == ["--echo"]:
        datagrams(*sys.argv[2:])
    else:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument("binary", type=Path)
        mode = parser.add_mutually_exclusive_group()
        mode.add_argument("--expect-blocked", action="store_true")
        mode.add_argument("--stress", type=int, metavar="SEED")
        mode.add_argument("--shuffle", type=int, metavar="SEED")
        mode.add_argument("--tcp-roam", dest="shuffle", action="store_const", const="tcp")
        mode.add_argument("--ice", action="store_true")
        mode.add_argument("--ice-udp", action="store_true")
        mode.add_argument("--turn", type=Path, metavar="SERVER")
        mode.add_argument("--mobile-tcp", type=Path, metavar="FLOW_TEST")
        args = parser.parse_args()
        run(args.binary.resolve(strict=True), args.expect_blocked, args.stress, args.ice, args.ice_udp,
            args.shuffle, args.turn.resolve(strict=True) if args.turn else None,
            args.mobile_tcp.resolve(strict=True) if args.mobile_tcp else None)
