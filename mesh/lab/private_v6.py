# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Xtrim #47. IPv4 enrollment, then two ULA paths to one fixed peer.
sudo unshare -m -n --propagation private python3 -B mesh/lab/private_v6.py ./build/xtrim
Append --dual-delay for a live IPv4/ULA preference test with tc netem.
Use --no-default for specific ULA routes only or --asymmetric for
packets reaching a signed ULA owned by another local interface.
Requires the same isolated Linux guest as multi_uplink.py. All application
sockets stay on the signed IPv4 member addresses for the entire handoff.
"""
import json
import os
import re
import socket
import struct
import subprocess as sp
import sys
import tempfile
import time
from contextlib import ExitStack
from pathlib import Path
from time import monotonic as now

from managed import Managed
from multi_uplink import (CHECK, LEASE, NOTICE, TRAFFIC, SRC, DST, GW,
                          Wire, cmd, emit, gate, inside, ip, stop)

A = {"r": "fd47:41::2", "s": "fd47:42::2"}
NEXT = {"r": "fd47:41::1", "s": "fd47:42::1"}
B = "fd47:43::2"
VIA = {"r": "fd47:43::1", "s": "fd47:43::3"}


def v6(n, *args):
    return ip(n, "-6", *args)


def counts(n, family):
    result = json.loads(cmd(*inside(n, "nft", "-j", "list", "chain", family, "lab", "gate")))
    return [field["counter"]["packets"] for row in result["nftables"]
            for field in row.get("rule", {}).get("expr", []) if "counter" in field]


def permit(n, data_only=False, blocked=False, large=False, family="ip6"):
    # No forward other than this fixed-port ULA pair. A must initiate.
    # NS/NA on each point-to-point link do not traverse the forward hook.
    chain = family+" lab gate"
    rules = ["flush chain "+chain]
    if not blocked:
        left, right = (A[n], B) if family == "ip6" else (SRC[n], DST)
        for src, dst in ((left, right), (right, left)):
            match = f"{family} saddr {src} {family} daddr {dst} udp sport 42421 udp dport 42421"
            if src == right and family == "ip6":
                match += " ct direction reply ct state established"
            size = "udp length > 1024 " if large else ""
            rules.append(f"add rule {chain} {match} {size}@th,64,8 4 counter accept")
            if large:
                # XL2D, then KL_SOURCE at UDP payload offset 9. Count only
                # large source records, never parity, reports or probes.
                rules.append(f"add rule {chain} {match} {size}@th,64,32 0x584c3244 @th,136,8 0x41 counter accept")
            if not data_only:
                rules.append(f"add rule {chain} {match} counter accept")
        if large:
            # Independent physical ping traverses the same delayed egress.
            protocol = "ipv6-icmp" if family == "ip6" else "icmp"
            rules.append(f"add rule {chain} meta l4proto {protocol} accept")
    rules.append(f"add rule {chain} counter drop")
    cmd(*inside(n, "nft", "-f", "-"), data="\n".join(rules)+"\n")


class Standby(Wire):
    """Only match reciprocal checks on S. Do not record or print payloads."""
    def read(self):
        left, right = (socket.inet_pton(socket.AF_INET6, ip6) for ip6 in (A["s"], B))
        while True:
            try:
                packet, control, _, _ = self.sock.recvmsg(160, socket.CMSG_SPACE(16))
            except BlockingIOError:
                return self.stats.copy()
            if len(packet) < 52 or packet[0] >> 4 != 6 or packet[6] != 17:
                continue
            direction = {left+right: "ab", right+left: "ba"}.get(packet[8:40])
            if not direction or struct.unpack("!HH", packet[40:44]) != (42421, 42421):
                continue
            msg = packet[48:]
            if msg[:4] not in (b"AXQ7", b"AXR3"):
                continue
            stamp = next(v for level, kind, v in control
                         if level == socket.SOL_SOCKET and kind == self.timestamp)
            sec, ns = struct.unpack("=qq" if len(stamp) == 16 else "=ii", stamp)
            at = sec+ns/1e9+self.clock_offset
            if len(msg) == 100 and msg.startswith(b"AXQ7"):
                self.sent[direction, msg[4:36]] = at
                self.stats[direction+"_checks"] += 1
            elif len(msg) == 68 and msg.startswith(b"AXR3"):
                rev = direction[::-1]
                sent = self.sent.pop((rev, msg[4:36]), None)
                if sent is not None and 0 <= at-sent < CHECK:
                    self.confirmed[rev] = at
                    self.stats[rev+"_replies"] += 1


def run(binary, mode):
    dual = mode == "--dual-delay"
    if not __debug__ or os.geteuid() or any(os.readlink(f"/proc/self/ns/{kind}") ==
            os.readlink(f"/proc/1/ns/{kind}") for kind in ("net", "mnt")):
        raise SystemExit("requires root, assertions and private network and mount namespaces")
    assert len(cmd("ip", "-o", "link").splitlines()) == 1 and not cmd("ip", "-4", "route")
    os.umask(0o077)
    os.environ.update(LC_ALL="C", AXIS_HINT_MQTT="", AXIS_INVITE_STUN="", AXIS_MESH_USER="configured")
    os.environ.pop("AXIS_MESH_IPV4_ONLY", None)
    cmd("mount", "--make-rprivate", "/")
    cmd("mount", "-t", "tmpfs", "tmpfs", "/run")
    for folder in ("/run/netns", "/run/axis"):
        Path(folder).mkdir()
    cmd("ip", "link", "add", "sw", "type", "bridge")
    cmd("ip", "link", "set", "sw", "up")
    live = {}

    def launch(node, name, *args):
        with (root/name).open("w") as log:
            p = sp.Popen(inside(node, *args), stdout=log, stderr=sp.STDOUT)
        stack.callback(stop, p)
        return p

    def wait(test, timeout=LEASE):
        end = now()+timeout
        while True:
            assert all(p.poll() is None for p in live.values()), "a live session ended"
            if test():
                return
            if now() >= end:
                raise TimeoutError({n: counts(n, "ip6") for n in "rs"})
            time.sleep(.02)

    def link(n):
        dev = "main0" if n == "r" else "aux0"
        cmd("ip", "link", "add", dev, "netns", "a", "type", "veth", "peer", "edge", "netns", n)
        for node, iface, addr in ((n, "edge", NEXT[n]), ("a", dev, A[n])):
            ip(node, "link", "set", iface, "up")
            v6(node, "addr", "add", addr+"/64", "dev", iface, "nodad")
        if n == "r":
            ip("a", "addr", "add", SRC[n]+"/24", "dev", dev)
            ip(n, "addr", "add", SRC[n][:-1]+"1/24", "dev", "edge")
            ip("a", "route", "add", "default", "via", SRC[n][:-1]+"1")
            target = B+"/128" if mode == "--no-default" else "default"
            v6("a", "route", "add", target, "via", NEXT[n], "dev", dev, "src", A[n])
        else:
            v6("a", "route", "add", B+"/128", "via", NEXT[n], "dev", dev, "src", A[n], "table", "202")
            v6("a", "rule", "add", "priority", "201", "from", A[n], "lookup", "202")
            v6("a", "rule", "add", "priority", "202", "oif", dev, "lookup", "202")
            for key, value in (("oif", dev), ("from", A[n])):
                assert "dev aux0" in v6("a", "route", "get", B, key, value)

    def paired():
        return all(pair[1-i] in mesh.handshakes(n) for i, n in enumerate("ab"))

    def fresh(start):
        # TCP has at most one request in flight. For UDP use the request
        # timestamp in private_fallback.py to exclude delayed replies.
        result = {"tcp": max(0, sum(t > start for t in stamps())-int(dual))}
        for node in "ab":
            result["udp_"+node] = sum(int(fields[1]) > start for fields in
                (line.split() for line in mesh.log(node+"-udp").splitlines()) if len(fields) == 2)
        return result

    def progress(phase, n):
        start = time.monotonic_ns()
        before = counts(n, "ip6")
        wait(lambda: min(fresh(start).values()) >= 5 and fresh(start)["tcp"] >= 10)
        after = counts(n, "ip6")
        assert after[0] > before[0] and after[2] > before[2], (before, after)
        assert paired() and "dev main0" in v6("a", "route", "get", B)
        assert counts("r", "ip")[0] > 0, "IPv4 blocking was not exercised"
        emit(phase=phase, via=n, outer6=after, new_echoes=fresh(start),
             sample_ms=round((time.monotonic_ns()-start)/1e6, 2))

    def stamps():
        return [int(t) for t in mesh.log("stream").splitlines() if t.isdecimal()]

    def dual_delay():
        # R forwards IPv4 only. S forwards ULA only. Count full encrypted
        # records separately from handshake, probes, notices and empty ACKs.
        def stats():
            def totals(router, family):
                raw_ab, coded_ab, other_ab, raw_ba, coded_ba, other_ba, drops = counts(router, family)
                return raw_ab+coded_ab, other_ab, raw_ba+coded_ba, other_ba, drops
            return {"r4": totals("r", "ip"), "s6": totals("s", "ip6")}

        def steady(phase, chosen):
            other = "s6" if chosen == "r4" else "r4"
            start = now()
            while now()-start < LEASE:
                before = stats()
                mark = time.monotonic_ns()
                time.sleep(NOTICE)
                echoes = fresh(mark)
                after = stats()
                delta = {name: [y-x for x, y in zip(before[name], after[name])] for name in after}
                data = {name: (v[0], v[2]) for name, v in delta.items()}
                small = {name: (v[1], v[3]) for name, v in delta.items()}
                # Requiring a whole stable interval excludes a transient
                # duplicate on the better link while IPv4 still carries data.
                good = (min(data[chosen]) >= 5 and not any(data[other]) and
                        min(echoes.values()) >= 5 and
                        (phase == "first" or min(small[other]) > 0))
                emit(phase=phase, expected=chosen, stable=good, data_ab_ba=data,
                     other_udp_ab_ba=small, new_echoes=echoes, elapsed_s=round(now()-start, 3))
                assert all(p.poll() is None for p in live.values()) and paired()
                if good:
                    return
            raise AssertionError("no stable bidirectional service on "+chosen)

        def delay(router, ms):
            cmd(*inside(router, "tc", "qdisc", "replace", "dev", "field0",
                        "root", "netem", "delay", f"{ms}ms"))

        def slow_but_live(router):
            family, dev, dst = ("-4", "main0", DST) if router == "r" else ("-6", "aux0", B)
            reply = cmd(*inside("a", "ping", family, "-n", "-c1", "-W3", "-I", dev, dst))
            rtt = float(re.search(r"time[=<]([\d.]+)", reply)[1])
            assert rtt > 350, reply
            emit(slow_router=router, physical_rtt_ms=rtt)

        permit("s", large=True)
        delay("r", 1)
        delay("s", 10)
        steady("first", "r4")
        wire = Standby(stack)
        link("s")

        def reciprocal():
            wire.read()
            return all(d in wire.confirmed and now()-wire.confirmed[d] < NOTICE+CHECK for d in ("ab", "ba"))

        wait(reciprocal)
        emit(phase="standby-ula", proofs=wire.read())
        steady("both-ready", "r4")
        delay("r", 400)
        slow_but_live("r")
        steady("slow-ipv4", "s6")
        slow_but_live("r")
        # Make the reverse preference equally unambiguous without closing S.
        delay("r", 1)
        time.sleep(NOTICE)
        delay("s", 400)
        slow_but_live("s")
        steady("slow-ipv6", "r4")
        slow_but_live("s")
        assert "dev main0" in ip("a", "route", "get", DST)
        assert "dev aux0" in v6("a", "route", "get", B, "oif", "aux0")
        ts = stamps()
        drops = {n: next(row["drops"] for row in json.loads(cmd(*inside(
            n, "tc", "-s", "-j", "qdisc", "show", "dev", "field0"))) if row["kind"] == "netem")
                 for n in "rs"}
        assert not any(drops.values()), drops
        emit(phase="dual-complete", qdisc_drops=drops, tcp_echoes=len(ts), tcp_bytes_per_direction=1024*len(ts),
             max_gap_ms=max(y-x for x, y in zip(ts, ts[1:]))/1e6)

    with ExitStack() as stack:
        root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        for n in "abrs":
            cmd("ip", "netns", "add", n)
            stack.callback(cmd, "ip", "netns", "del", n)
            (root/(n+"-run")).mkdir()
            ip(n, "link", "set", "lo", "up")
            cmd(*inside(n, "sysctl", "-qw", "net.ipv6.conf.all.disable_ipv6=0",
                        "net.ipv6.conf.default.disable_ipv6=0"))
            if n in "rs":
                cmd(*inside(n, "sysctl", "-qw", "net.ipv4.ip_forward=1", "net.ipv6.conf.all.forwarding=1"))
                for family in ("ip", "ip6"):
                    cmd(*inside(n, "nft", "-f", "-"), data=f"add table {family} lab\n"
                        f"add chain {family} lab gate {{ type filter hook forward priority filter; policy drop; }}\n")
                permit(n, blocked=True)
            if n != "a":
                cmd("ip", "link", "add", n+"0", "type", "veth", "peer", "field0", "netns", n)
                cmd("ip", "link", "set", n+"0", "master", "sw")
                cmd("ip", "link", "set", n+"0", "up")
                ip(n, "link", "set", "field0", "up")
                v6(n, "addr", "add", (B if n == "b" else VIA[n])+"/64", "dev", "field0", "nodad")
        ip("b", "addr", "add", DST+"/24", "dev", "field0")
        ip("r", "addr", "add", GW["r"]+"/24", "dev", "field0")
        ip("b", "route", "add", "default", "via", GW["r"])
        if mode != "--no-default":
            v6("b", "route", "add", "default", "via", VIA["r"], "dev", "field0", "src", B)
        for n in "rs":
            v6("b", "route", "add", A[n]+"/128", "via", VIA[n], "dev", "field0")
        link("r")
        if mode == "--no-default":
            for node in "ab":
                assert not v6(node, "route", "show", "default").strip()
            emit(phase="no-ipv6-default")
        gate("r", "add rule ip lab gate counter accept\n")
        mesh = Managed(binary, root, inside, launch, wait)
        mesh.run("b", "create", root/"net", data="fixture\n")
        b = mesh.tunnel("b", "connect")
        wait(lambda: "Signed peer routes ready" in mesh.log("b"))
        a = mesh.enroll("a", "b")
        pair = [mesh.address(n) for n in "ab"]
        wait(paired)
        assert counts("r", "ip")[0] > 0
        stop(a)
        stop(b)
        emit(phase="enrolled-ipv4", members=pair)
        if mode == "--asymmetric":
            # Keep the enrolled destination on B, but deliver packets to
            # field0. Unbound replies would use a different address and
            # fail the forwarder's exact source/destination check.
            via = "fd47:43::55"
            v6("b", "addr", "add", via+"/64", "dev", "field0", "nodad")
            v6("b", "addr", "del", B+"/64", "dev", "field0")
            v6("b", "addr", "add", B+"/128", "dev", "lo", "nodad")
            v6("r", "route", "replace", B+"/128", "via", via, "dev", "field0")
            assert "src "+via in v6("b", "route", "get", A["r"])
            emit(phase="asymmetric", signed=B, default_source=via)
        # Both processes are cold. No IPv6 route was ever usable by Mesh
        # during admission. Require the original, signed ULA hint on A.
        for n in "rs":
            gate(n, "add rule ip lab gate counter drop\n")
        if dual:
            permit("r", large=True, family="ip")
        else:
            permit("r")
        live["b"] = mesh.tunnel("b", "connect")
        wait(lambda: "Signed peer routes ready" in mesh.log("b"))
        assert not any(counts("r", "ip6")[:-1])
        live["a"] = mesh.tunnel("a", "connect")
        wait(lambda: "Signed peer routes ready" in mesh.log("a"))
        wait(paired, 2*LEASE)
        live["server"] = launch("b", "server.log", sys.executable, "-B", TRAFFIC, "server", *pair)
        wait(lambda: "ready" in mesh.log("server"))
        live["stream"] = launch("a", "stream.log", sys.executable, "-B", TRAFFIC, "client", *pair, "--rekey")
        for i, n in enumerate("ab"):
            live[n+"-udp"] = launch(n, n+"-udp.log", sys.executable, "-B",
                             TRAFFIC.with_name("private_fallback.py"), "--echo", pair[i], pair[1-i])
        if dual:
            dual_delay()
            return
        progress("first-ula", "r")
        if mode == "--asymmetric":
            time.sleep(NOTICE)
            progress("signed-reply-source", "r")
            return
        wire = Standby(stack)
        permit("s")
        link("s")
        def warm():
            wire.read()
            return all(d in wire.confirmed and now()-wire.confirmed[d] < NOTICE+CHECK for d in ("ab", "ba"))
        wait(warm)
        progress("both-ready", "r")
        wait(warm)
        emit(phase="standby", proofs=wire.read())
        permit("s", data_only=True)
        frozen = now()
        try:
            permit("r", blocked=True)
            cut = time.monotonic_ns()
            wait(lambda: sum(t > cut for t in stamps()) >= 3, CHECK-.1)
            active = counts("s", "ip6")
            assert active[0] and active[1], active
        finally:
            permit("s")
        assert now()-frozen < CHECK
        assert counts("r", "ip6")[0] > 0
        emit(phase="cut", first_tcp_ms=round((next(t for t in stamps() if t > cut)-cut)/1e6, 2))
        progress("only-aux-ula", "s")
        permit("r")
        time.sleep(NOTICE)
        permit("s", blocked=True)
        progress("only-main-ula", "r")
        ts = stamps()
        emit(phase="done", tcp_echoes=len(ts), tcp_bytes_per_direction=1024*len(ts),
             max_gap_ms=max(y-x for x,y in zip(ts,ts[1:]))/1e6,
             ipv4_drops={n: counts(n, "ip")[0] for n in "rs"})


if __name__ == "__main__":
    if len(sys.argv) < 2 or sys.argv[2:] not in ([], ["--dual-delay"], ["--no-default"], ["--asymmetric"]):
        raise SystemExit(__doc__)
    run(Path(sys.argv[1]).resolve(strict=True), sys.argv[2] if len(sys.argv) == 3 else "")
