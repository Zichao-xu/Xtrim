# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Cold private member relay. In a fresh isolated Linux lab with TUN, iproute2 and nft:
sudo unshare -m -n --propagation private python3 -B mesh/lab/relay_legs.py ./build/xtrim --legs tt
Each letter selects TCP or UDP for A-H and B-H respectively. Add --via-member to pin H.
Use --two-relays alone to test split volunteer choice, convergence and failover with UDP legs.
Use --cold-turn /tmp/xt46-turn (built from turn.c) or --cold-ice to establish
ICE over H before any application traffic, then stop H and restore fixed UDP.
--warm-ice first keeps fixed UDP and two live volunteer logins while
the paired clients validate ICE. Then only high-port UDP can carry data.
--warm-turn /tmp/xt46-turn repeats this with private TCP and TURN.
--gateway-down gives A an explicitly configured but unroutable gateway.
--cold-tcp permits only simultaneous high-port TCP between A and B. Add
--expect-stall to check the old failure after H stops. Requires tc netem.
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
from private_fallback import HERE as ECHO, LEASE, TRAFFIC, TURN, TURN_PORT, allocations, cmd, inside, stop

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
            if mode == "warm":
                rules.append(f'{on} ip saddr {LAN[src]} ip daddr {LAN[dst]} '
                             f'udp sport 42421 udp dport 42421 counter accept comment "fixed-{src}{dst}"')
                mode = "ice"
            if mode in ("ice", "simultaneous", "restore"):
                proto = "udp" if mode == "ice" else "tcp"
                # Exclude either fixed port explicitly, before allowing
                # high ports. A fixed listener must not mask a lost stream.
                for field in ("sport","dport"):
                    rules.append(f'{on} ip saddr {LAN[src]} ip daddr {LAN[dst]} '
                                 f'{proto} {field} 42421 counter drop')
            if mode == "u":
                test = "udp sport 42421 udp dport 42421"
            elif mode == "private":
                # Either endpoint may dial. Reject simultaneous high-port
                # TCP so the signed listener is the only direct path.
                for field in ("sport","dport"):
                    rules.append(f'{on} ip saddr {LAN[src]} ip daddr {LAN[dst]} '
                                 f'tcp {field} 42421 counter accept comment "{src}{dst}"')
                continue
            elif mode == "turn":
                # Only T's listener. The two allocated relay ports can
                # communicate over T's loopback but not with A or B directly.
                test = f"udp {'dport' if dst == 't' else 'sport'} {TURN_PORT}"
            elif mode == "ice":
                test = "udp sport 1024-65535 udp dport 1024-65535"
            elif mode in ("simultaneous", "restore"):
                if mode == "restore":
                    rules.append(f'{on} ip saddr {LAN[src]} ip daddr {LAN[dst]} udp sport 42421 udp dport 42421 accept')
                test = "tcp sport 1024-65535 tcp dport 1024-65535"
                rules.append(f'{on} ip saddr {LAN[src]} ip daddr {LAN[dst]} {test} '
                             f'tcp flags & (syn | ack) == syn counter comment "syn-{src}{dst}"')
            elif mode == "t":
                test = "tcp sport 42421" if dst == "h" else "tcp dport 42421"
            else:
                assert mode == "invite"
                test = "tcp dport 42420" if dst == "h" else "tcp sport 42420"
            rules.append(f'{on} ip saddr {LAN[src]} ip daddr {LAN[dst]} {test} counter accept comment "{src}{dst}"')
        rules.append(on+" counter drop")
        cmd(*inside(dst, "nft", "-f", "-"), data="\n".join(rules)+"\n")


def counters(syn=False):
    result = {}
    for dst in LAN:
        table = json.loads(cmd(*inside(dst, "nft", "-j", "list", "chain", "inet", "lab", "wire")))
        for row in table["nftables"]:
            rule = row.get("rule", {})
            label = rule.get("comment", "")
            if label and label.startswith("syn-") == syn:
                result[label] = result.get(label, 0) + next(
                    x["counter"]["packets" if syn else "bytes"] for x in rule["expr"] if "counter" in x)
    return result


def run(binary, legs, pinned, two, turn=None, ice=False, tcp=False, expect_stall=False, warm=False,
        gateway_down=False):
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
    cold = bool(turn or ice or tcp)
    if turn:
        # T runs only the existing lab server. H remains a separate volunteer.
        LAN.update(a="172.23.45.1", b="172.23.45.2", h="172.23.45.4", t=TURN)

    def launch(n, log, *args):
        with (root/log).open("w") as f:
            p = sp.Popen(inside(n, *args), stdout=f, stderr=sp.STDOUT)
        stack.callback(stop, p)
        return p

    def tcp_rows(n):
        rows = cmd(*inside(n, "sh", "-ec", "cat /proc/net/tcp; "
                           "if test -r /proc/net/tcp6; then cat /proc/net/tcp6; fi"))
        return [line.split()[1:4] for line in rows.splitlines()]

    def high_ports():
        # Match both ends of the same established outer socket. The
        # application streams use the tunnel addresses and cannot match.
        addr = {n: f'{int.from_bytes(socket.inet_aton(LAN[n]), sys.byteorder):08X}' for n in "ab"}
        reverse = tcp_rows("b")
        for src, dst, state in tcp_rows("a"):
            if state != "01" or [dst, src, state] not in reverse:
                continue
            if src.split(":")[0] != addr["a"] or dst.split(":")[0] != addr["b"]:
                continue
            ports = tuple(int(x.split(":")[1], 16) for x in (src, dst))
            if min(ports) >= 1024 and 42421 not in ports:
                return ports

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

    def flowing(kind, edges, via=None, extra=()):
        before = counters()
        if via:
            assert common() == via and not {"ab", "ba", "hj", "jh"}.intersection(before), before
        else:
            assert set(before) == set(edges) | set(extra), before
        begin = time.monotonic_ns()
        def count(name):
            rows = mesh.log(name).splitlines()
            if not cold:
                return len(rows)
            # UDP echoes carry the request timestamp. Exclude the one TCP
            # echo that could already have been in flight at the transition.
            count = sum(int(line.split()[-1]) >= begin for line in rows)
            return max(0, count - int(name.startswith("tcp")))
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
        ips = {n: mesh.address(n) for n in LAN if n != "t"}
        assert len(mesh.members("h")) == len(others)+1 == len(set(ips.values()))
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
        if tcp:
            # The encrypted offers are one-shot. Permit both ephemeral
            # SYNs from startup and let them cross, as in wan.py --tcp.
            for n in "ab":
                # Do not delay H's UDP signalling along with the SYN.
                cmd("tc", "qdisc", "add", "dev", n+"1", "root", "handle", "1:",
                    "prio", "bands", "2", "priomap", *(["0"]*16))
                cmd("tc", "qdisc", "add", "dev", n+"1", "parent", "1:2", "netem", "delay", "60ms")
                cmd("tc", "filter", "add", "dev", n+"1", "parent", "1:", "protocol", "ip",
                    "prio", "1", "u32", "match", "ip", "protocol", "6", "0xff", "flowid", "1:2")
            gate({**edges, "ab": "simultaneous"})
        elif warm and turn:
            gate({**edges, "ab": "private"})
        else:
            gate(edges)
        volunteers.update("hj" if two else "h")
        for v in volunteers:
            live[v] = mesh.tunnel(v, "connect", "--share-relay")
        wait(lambda: all("Signed peer routes ready" in mesh.log(v) for v in volunteers))
        args = ("--via-member", ips["h"]) if pinned else ()
        if turn:
            credentials = root/"turn.credentials"
            credentials.write_text(f"{TURN} {TURN_PORT} fixture {os.urandom(32).hex()}\n")
            live["turn"] = launch("t", "turn.log", turn, credentials)
            wait(lambda: "ready" in mesh.log("turn"))
            args = ("--ice-net", TURN+"/32", "--turn-file", credentials)
        elif ice:
            args = ("--ice-net", "172.23.46.0/24")
        start = clock()
        for n in "ab":
            extra = ()
            if gateway_down and n == "a":
                gateway = "172.23.47.1"  # not on this LAN, no default route
                assert sp.run(inside(n,"ip","route","get",gateway), capture_output=True).returncode != 0
                extra = ("--mapping", "auto", "--gateway", gateway, "--lease", str(LEASE))
            live[n] = mesh.tunnel(n, "connect", *args, *extra)
        if two:
            wait(lambda: logged_in() == {"a": "h", "b": "j"})
            assert all(ips[other] not in mesh.handshakes(n) for n, other in ("ab", "ba"))
            print("Verified separate live logins A-H and B-J", flush=True)
            edges.update(aj="u", bh="u")
            gate(edges)
            start = clock()
            wait(lambda: common() and path("relay"))
        if warm and turn:
            wait(lambda: common() == "h" and path("direct"))
        else:
            wait(lambda: all("Member seed connected" in mesh.log(n) and
                             "member relay received ciphertext" in mesh.log(n) for n in "ab"))
            if not tcp:
                wait(lambda: path("relay"))
        for n, kind in zip("ab", "uu" if two else legs):
            if kind == "t":
                assert ips[n]+" TCP direct" in mesh.log("h") and ips["h"]+" TCP direct" in mesh.log(n)
        print("Common relay" if two else "Cold relay", common() if two else legs,
              "explicit" if pinned else "automatic", round(clock()-start, 3), flush=True)

        if tcp:
            helper = ("ah", "ha", "bh", "hb")
            candidates = {"ab": "simultaneous"}
            wait(lambda: high_ports() and all(ips[other]+" TCP direct" in mesh.log(n)
                                              for n, other in ("ab", "ba")))
            ports = high_ports()
            syns = counters(syn=True)
            assert ports and common() == "h" and all(syns.get(k) for k in ("syn-ab", "syn-ba")), syns
            print("Authenticated simultaneous open", ports, "SYNs", syns, flush=True)
            for n in "ab":
                cmd("tc", "qdisc", "del", "dev", n+"1", "root")
        elif cold:
            # No application or external broker can trigger this exchange.
            # In the warm TURN case the pair can already use private TCP.
            helper = ("ah", "ha", "bh", "hb")
            expected_edges = helper + (("ab", "ba") if warm and turn else ())
            assert common() == "h" and set(counters()) == set(expected_edges)
            wait(lambda: all(ips[other] in mesh.handshakes(n) for n, other in ("ab", "ba")))
            if turn:
                assert not allocations("t")
            candidates = {"at": "turn", "bt": "turn"} if turn else {"ab": "ice"}
            if warm:
                if not turn:
                    gate({**edges, "ab": "u"})
                    wait(lambda: path("direct"))
            else:
                gate({**edges, **candidates})
                wait(lambda: all("ICE selected " + ("TURN" if turn else n+"0") in mesh.log(n) for n in "ab"))
                if turn:
                    assert len(allocations("t")) == 2
                assert common() == "h"
                print("ICE selected before first application traffic", flush=True)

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
        if cold:
            kind = "relay" if turn else "direct"
            wire = ("at", "ta", "bt", "tb") if turn else ("ab", "ba")
            if warm:
                flowing("direct", ("ab", "ba"), extra=helper)
                assert common() == "h"
                marks = {n: len(mesh.log(n)) for n in "ab"}
                gate({**edges, **candidates, "ab": "private" if turn else "warm"})
                fixed = ("ab", "ba") if turn else ("fixed-ab", "fixed-ba")
                print("Direct path active with both volunteer logins, waiting for ICE", flush=True)
                wait(lambda: all("ICE selected "+("TURN" if turn else n+"0") in mesh.log(n)[marks[n]:]
                                 for n in "ab"))
                assert common() == "h"
                assert all(counters()[e] for e in wire)
                if turn:
                    assert len(allocations("t")) == 2
                flowing("direct", fixed, extra=helper+wire)
                assert common() == "h"
                print("ICE proved while the direct path and both volunteer logins stayed up", flush=True)
            else:
                flowing(kind, wire, extra=helper)
            if tcp:
                assert high_ports() == ports
            volunteers.remove("h")
            stop(live.pop("h"))
            gate(candidates)
            print("H stopped, only", "high-port TCP" if tcp else "TURN" if turn else "host ICE", flush=True)
            if tcp:
                wait(lambda: all("Seed unavailable" in mesh.log(n) for n in "ab"))
                if expect_stall:
                    # The known failure loses application traffic after
                    # H leaves. The old process may also retire its silent
                    # outer socket. Both clients and all four apps must live.
                    begin = time.monotonic_ns()
                    time.sleep(2)  # one member notice interval
                    fresh = {k: sum(int(row.split()[-1]) >= begin for row in mesh.log(k).splitlines())
                             for k in streams}
                    assert all(p.poll() is None for p in live.values())
                    assert all(v <= int(k.startswith("tcp")) for k, v in fresh.items()), fresh
                    print("Expected stall after H left, outer TCP before and after", ports, high_ports(), fresh, flush=True)
                    return
                assert high_ports() == ports
            flowing(kind, wire)
            if tcp:
                assert high_ports() == ports
            else:
                expected = "relay to relay" if turn else "host to"
                assert all("ICE received ciphertext "+expected in mesh.log(n) for n in "ab")
            marks = {n: len(mesh.log(n)) for n in "ab"}
            gate({**(candidates if turn else {}), "ab": "restore" if tcp else "u"})
            wait(lambda: all(ips[other]+" IPv4" in mesh.log(n)[marks[n]:] for n, other in ("ab", "ba")))
            if turn:
                wait(lambda: all(all(text in mesh.log(n)[marks[n]:] for text in
                                    ("TURN release requested", "ICE released")) for n in "ab"))
                wait(lambda: not allocations("t"))
                print("Both allocations closed", flush=True)
            gate({"ab": "u"})
            flowing("direct", ("ab", "ba"))
            return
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
        if gateway_down:
            wait(lambda: "Mapping gateway unavailable" in mesh.log("a"))
            assert "outbound and return confirmed" in mesh.log("a")
            print("Unroutable gateway, authenticated relay still active", flush=True)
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
    parser.add_argument("--legs", choices=("tt", "tu", "ut"))
    parser.add_argument("--via-member", action="store_true")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--two-relays", action="store_true")
    mode.add_argument("--gateway-down", action="store_true")
    mode.add_argument("--cold-turn", type=Path, metavar="SERVER")
    mode.add_argument("--warm-turn", type=Path, metavar="SERVER")
    mode.add_argument("--cold-ice", action="store_true")
    mode.add_argument("--warm-ice", action="store_true")
    mode.add_argument("--cold-tcp", action="store_true")
    parser.add_argument("--expect-stall", action="store_true")
    args = parser.parse_args()
    if args.expect_stall and not args.cold_tcp:
        parser.error("--expect-stall requires --cold-tcp")
    if args.two_relays and args.via_member:
        parser.error("--two-relays tests automatic selection")
    turn = args.cold_turn or args.warm_turn
    cold = turn or args.cold_ice or args.cold_tcp or args.warm_ice
    if cold and (args.legs or args.via_member):
        parser.error("Cold tests use automatic volunteer discovery over UDP legs")
    if args.gateway_down and args.legs:
        parser.error("--gateway-down requires UDP legs")
    run(args.binary.resolve(strict=True), args.legs or ("uu" if cold or args.gateway_down else "tt"),
        args.via_member, args.two_relays, turn.resolve(strict=True) if turn else None,
        args.cold_ice or args.warm_ice, args.cold_tcp, args.expect_stall, bool(args.warm_ice or args.warm_turn),
        args.gateway_down)
