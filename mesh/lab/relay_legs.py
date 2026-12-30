# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Cold private member relay. In a fresh isolated Linux lab with TUN, iproute2 and nft:
sudo unshare -m -n --propagation private python3 -B mesh/lab/relay_legs.py ./build/xtrim --legs tt
Each letter selects TCP or UDP for A-H and B-H respectively. Add --via-member to pin H.
Use --two-relays alone to test split volunteer choice, convergence and failover with UDP legs.
"""
import argparse
import json
import os
import socket
import subprocess as sp
import sys
import tempfile
import time
from contextlib import ExitStack
from pathlib import Path
from time import monotonic as clock

from managed import Managed
from private_fallback import HERE as ECHO, LEASE, TRAFFIC, cmd, inside, stop

LAN = dict(a="172.23.46.1", b="172.23.46.2", h="172.23.46.3")


def gate(edges):
    # Filter all IP traffic at each physical ingress, including broadcasts.
    # TCP relay legs only admit H-originated connections to the other members.
    for dst in LAN:
        rules = ["flush chain inet lab wire"]
        on = f'add rule inet lab wire iifname "{dst}0"'
        for edge, mode in edges.items():
            if dst not in edge:
                continue
            src = edge.replace(dst, "")
            if mode == "u":
                test = "udp sport 42421 udp dport 42421"
            elif mode == "t":
                test = "tcp sport 42421" if dst == "h" else "tcp dport 42421"
            else:
                assert mode == "invite"
                test = "tcp dport 42420" if dst == "h" else "tcp sport 42420"
            rules.append(f'{on} ip saddr {LAN[src]} ip daddr {LAN[dst]} {test} counter accept comment "{src}{dst}"')
        rules.append(on+" counter drop")
        cmd(*inside(dst, "nft", "-f", "-"), data="\n".join(rules)+"\n")


def counters():
    result = {}
    for dst in LAN:
        table = json.loads(cmd(*inside(dst, "nft", "-j", "list", "chain", "inet", "lab", "wire")))
        for row in table["nftables"]:
            rule = row.get("rule", {})
            if "comment" in rule:
                result[rule["comment"]] = next(x["counter"]["bytes"] for x in rule["expr"] if "counter" in x)
    return result


def run(binary, legs, pinned, two):
    if not __debug__ or os.geteuid() or any(os.readlink(f"/proc/self/ns/{ns}") ==
            os.readlink(f"/proc/1/ns/{ns}") for ns in ("net", "mnt")):
        raise SystemExit("requires root, assertions and private mount and network namespaces")
    assert len(cmd("ip", "-o", "link").splitlines()) == 1 and not cmd("ip", "-4", "route")
    os.umask(0o077)
    os.environ.update(AXIS_HINT_MQTT="", AXIS_INVITE_STUN="", AXIS_MESH_IPV4_ONLY="1",
                      AXIS_MESH_USER="configured", LC_ALL="C")
    cmd("mount", "--make-rprivate", "/")
    cmd("mount", "-t", "tmpfs", "tmpfs", "/run")
    for directory in ("/run/axis", "/run/netns"):
        Path(directory).mkdir()
    live, streams, volunteers = {}, [], set()
    if two:
        LAN["j"] = "172.23.46.4"

    def launch(n, log, *args):
        with (root/log).open("w") as f:
            p = sp.Popen(inside(n, *args), stdout=f, stderr=sp.STDOUT)
        stack.callback(stop, p)
        return p

    def tcp_rows(n):
        rows = cmd(*inside(n, "sh", "-ec", "cat /proc/net/tcp; "
                           "if test -r /proc/net/tcp6; then cat /proc/net/tcp6; fi"))
        return [line.split()[1:4] for line in rows.splitlines()]

    def address(n):
        return f'{int.from_bytes(socket.inet_aton(ips[n]), sys.byteorder):08X}'

    def listeners(n):
        # /proc/net/tcp stores IPv4 in native byte order. Also catch an
        # accidental IPv6/wildcard listener. State 0A is TCP_LISTEN.
        bound = [local for local, _, state in tcp_rows(n) if state == "0A"]
        assert bound == [f"{address(n)}:{42421:04X}"], (n, "unexpected relay listener", bound)
        return ips[n]+":42421"

    def logged_in():
        # A previous login message alone can outlive its stream. Require
        # the same established inner TCP tuple at BOTH ends right now.
        rows = {n: tcp_rows(n) for n in ("a", "b", *volunteers)}
        result = {}
        for n in "ab":
            log = mesh.log(n)
            if log.rfind("Member seed connected") <= log.rfind("Seed unavailable"):
                continue
            active = [v for v in volunteers for src, dst, state in rows[n]
                      if state == "01" and src.split(":")[0] == address(n)
                      and dst == f"{address(v)}:{42421:04X}" and [dst, src, "01"] in rows[v]]
            if len(active) == 1:
                result[n] = active[0]
        return result

    def common():
        now = logged_in()
        return now.get("a") if now.get("a") == now.get("b") else None

    def wait(check):
        end = clock()+2*LEASE
        while True:
            for name, p in live.items():
                assert p.poll() is None, (name, mesh.log(name)[-800:])
            for v in volunteers:
                if "Signed peer routes ready" in mesh.log(v):
                    listeners(v)
            if check():
                return
            if clock() > end:
                raise TimeoutError({n: mesh.log(n)[-800:] for n in live})
            time.sleep(.1)

    def path(kind):
        return all(any(p["ip"] == ips[other] and p.get("path") == kind for p in mesh.members(n))
                   for n, other in ("ab", "ba"))

    def flowing(kind, edges, via=None):
        before = counters()
        if via:
            assert common() == via and not {"ab", "ba", "hj", "jh"}.intersection(before), before
        else:
            assert set(before) == set(edges), before
        def count(name):
            return len(mesh.log(name).splitlines())
        mark = {name: count(name) for name in streams}
        wait(lambda: all(count(k) >= v+5 for k, v in mark.items()) and path(kind))
        after = counters()
        delta = {e: after[e]-before[e] for e in edges}
        assert all(v >= 5*1024 for v in delta.values()), delta
        if via:
            assert common() == via, "relay changed during measurement"
        assert all(ips[other] in mesh.handshakes(n) for n, other in ("ab", "ba"))
        print(kind, "outer bytes", delta, "new echoes", {k: count(k)-v for k, v in mark.items()},
              "listeners", {v: listeners(v) for v in volunteers}, flush=True)

    with ExitStack() as stack:
        root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        cmd("ip", "link", "add", "sw", "type", "bridge")
        cmd("ip", "link", "set", "sw", "up")
        for n, ip in LAN.items():
            cmd("ip", "netns", "add", n)
            stack.callback(cmd, "ip", "netns", "del", n)
            (root/(n+"-run")).mkdir()
            cmd("ip", "link", "add", n+"1", "type", "veth", "peer", "name", n+"0", "netns", n)
            cmd("ip", "link", "set", n+"1", "master", "sw")
            cmd("ip", "link", "set", n+"1", "up")
            cmd("ip", "-n", n, "addr", "add", ip+"/24", "dev", n+"0")
            for dev in ("lo", n+"0"):
                cmd("ip", "-n", n, "link", "set", dev, "up")
            assert not cmd("ip", "-n", n, "route", "show", "default")
            cmd(*inside(n, "nft", "-f", "-"), data="add table inet lab\n"
                "add chain inet lab wire { type filter hook input priority filter; policy accept; }\n")

        # No process has run connect yet, and no UDP or data port has been open.
        others = "abj" if two else "ab"
        gate({n+"h": "invite" for n in others})
        mesh = Managed(binary, root, inside, launch, wait)
        mesh.run("h", "create", root/"net", data="fixture\n")
        for n in others:
            server, token = mesh.invite("h", n)
            assert "Invitation delivered over TCP" in mesh.run(n, "accept", data=token.read_text())
            assert server.wait(timeout=LEASE) == 0
        ips = {n: mesh.address(n) for n in LAN}
        assert len(mesh.members("h")) == len(LAN) == len(set(ips.values()))
        if two:
            # Let ordinary signed roster propagation finish before splitting
            # the group. No relay or A-B path is available during setup.
            gate({n+"h": "u" for n in others})
            for n in LAN:
                live[n] = mesh.tunnel(n, "connect")
            expected = {(m["id"], m["ip"]) for m in mesh.members("h")}
            wait(lambda: all({(m["id"], m["ip"]) for m in mesh.members(n)} == expected for n in others))
            for n in LAN:
                stop(live.pop(n))
            edges = {"ah": "u", "bj": "u"}
        else:
            edges = dict(zip(("ah", "bh"), legs))
        gate(edges)
        volunteers.update("hj" if two else "h")
        for v in volunteers:
            live[v] = mesh.tunnel(v, "connect", "--share-relay")
        wait(lambda: all("Signed peer routes ready" in mesh.log(v) for v in volunteers))
        args = ("--via-member", ips["h"]) if pinned else ()
        start = clock()
        for n in "ab":
            live[n] = mesh.tunnel(n, "connect", *args)
        if two:
            wait(lambda: logged_in() == {"a": "h", "b": "j"})
            assert all(ips[other] not in mesh.handshakes(n) for n, other in ("ab", "ba"))
            print("Verified separate live logins A-H and B-J", flush=True)
            edges.update(aj="u", bh="u")
            gate(edges)
            start = clock()
            wait(lambda: common() and path("relay"))
        wait(lambda: all("Member seed connected" in mesh.log(n) and
                         "member relay received ciphertext" in mesh.log(n) for n in "ab"))
        wait(lambda: path("relay"))
        for n, kind in zip("ab", "uu" if two else legs):
            if kind == "t":
                assert ips[n]+" TCP direct" in mesh.log("h") and ips["h"]+" TCP direct" in mesh.log(n)
        print("Common relay" if two else "Cold relay", common() if two else legs,
              "explicit" if pinned else "automatic", round(clock()-start, 3), flush=True)

        for n, other in ("ab", "ba"):
            live["server"+n] = launch(n, "server"+n+".log", sys.executable, "-B", TRAFFIC,
                                      "server", ips[other], ips[n])
        wait(lambda: all("ready" in mesh.log("server"+n) for n in "ab"))
        for n, other in ("ab", "ba"):
            for proto, script, role in (("tcp", TRAFFIC, "client"), ("udp", ECHO, "--echo")):
                key = proto+n
                streams.append(key)
                live[key] = launch(n, key+".log", sys.executable, "-B", script, role, ips[n], ips[other],
                                   *(("--rekey",) if proto == "tcp" else ()))
        if two:
            active = common()
            assert active in volunteers
            other, = volunteers - {active}
            # Be certain the other two legs are available before cutting
            # the current relay. Keep all four application sockets alive.
            wait(lambda: all(ips[other] in mesh.handshakes(n) for n in "ab"))
            def legs_of(v):
                return ("a"+v, v+"a", "b"+v, v+"b")
            flowing("relay", legs_of(active), via=active)
            marks = {n: mesh.log(n).count("Member seed connected") for n in "ab"}
            start = clock()
            volunteers.remove(active)
            stop(live.pop(active))
            gate({"a"+other: "u", "b"+other: "u"})
            wait(lambda: common() == other and path("relay") and all(
                mesh.log(n).count("Member seed connected") > marks[n] for n in "ab"))
            print("Stopped", active, "both logged in to", other, round(clock()-start, 3), flush=True)
            flowing("relay", legs_of(other), via=other)
            return
        flowing("relay", ("ah", "ha", "bh", "hb"))
        # Allow direct UDP to prove itself, then isolate H completely. These
        # same application processes and sockets must keep delivering bytes.
        gate({**edges, "ab": "u"})
        wait(lambda: path("direct"))
        gate({"ab": "u"})
        flowing("direct", ("ab", "ba"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--legs", choices=("tt", "tu", "ut"), default="tt")
    parser.add_argument("--via-member", action="store_true")
    parser.add_argument("--two-relays", action="store_true")
    args = parser.parse_args()
    if args.two_relays and args.via_member:
        parser.error("--two-relays tests automatic selection")
    run(args.binary.resolve(strict=True), args.legs, args.via_member, args.two_relays)
