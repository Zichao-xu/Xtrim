# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Two private IPv4 uplinks to the same peer. Run in a fresh Linux lab:
sudo unshare -m -n --propagation private python3 -B mesh/lab/multi_uplink.py ./build/xtrim
Append --expect-single for the pre-multipath binary (5c506d0), --lose-check
for one missed standby probe or --slow for two links above 350 ms RTT.
Use --exit-move to replace the underlying default twice with an exit selected,
or --small to limit the standby before cutting the primary.
Requires TUN, iproute2, tc netem, nftables and iputils ping.
"""
import json
import os
import re
import signal
import socket
import struct
import subprocess as sp
import sys
import tempfile
import time
from collections import Counter, OrderedDict
from contextlib import ExitStack
from pathlib import Path
from time import monotonic as now

from managed import Managed

# A --main-- R --+-- private switch -- B
#   --aux--- S --+
# B has one address. Only a bound interface or source can select S on A.
SRC = {"r": "172.23.41.2", "s": "172.23.42.2"}
DST = "172.23.43.2"
GW = {"r": "172.23.43.1", "s": "172.23.43.3"}
CHECK = 3 * .350  # PATH_CHECK_MS in mesh/connect/connect.h
NOTICE = 2         # NOTICE_MS in mesh/connect/connect.h
LEASE = 15         # PATH_LEASE_MS
TRAFFIC = Path(__file__).with_name("traffic.py")


def emit(**fields):
    print(json.dumps(fields, sort_keys=True), flush=True)


def cmd(*args, data=None):
    return sp.check_output(args, text=True, input=data, timeout=8).strip()


def ip(n, *args):
    return cmd("ip", "-n", n, *args)


def inside(n, *args):
    return "ip", "netns", "exec", n, *args


def gate(n, rules=""):
    cmd(*inside(n, "nft", "-f", "-"), data="flush chain ip lab gate\n"+rules)


def dropped(n):
    rules = json.loads(cmd(*inside(n, "nft", "-j", "list", "chain", "ip", "lab", "gate")))
    return sum(e["counter"]["packets"] for item in rules["nftables"]
               for e in item.get("rule", {}).get("expr", []) if "counter" in e)


class Wire:
    """Observe only this lab's fixed UDP tuples at B's switch port.
    Keep transient challenges in memory, never report any packet contents.
    """
    def __init__(self, stack):
        self.sock = stack.enter_context(socket.socket(socket.AF_PACKET, socket.SOCK_DGRAM, socket.htons(3)))
        # Linux SO_TIMESTAMPNS timestamps the packet, not the later Python read.
        self.timestamp = getattr(socket, "SO_TIMESTAMPNS", 35)
        self.sock.setsockopt(socket.SOL_SOCKET, self.timestamp, 1)
        self.clock_offset = now()-time.time()
        self.confirmed = {}
        self.sock.bind(("b0", 3))  # ETH_P_ALL sees both directions
        self.sock.setblocking(False)
        self.tuples = {}
        for n, host in SRC.items():
            a, b = socket.inet_aton(host), socket.inet_aton(DST)
            self.tuples[a+b], self.tuples[b+a] = (n, "ab"), (n, "ba")
        self.sent, self.stats = {}, Counter()
        self.records = OrderedDict()

    def read(self):
        while True:
            try:
                packet, control, _, _ = self.sock.recvmsg(144, socket.CMSG_SPACE(16))
            except BlockingIOError:
                return self.stats.copy()
            if len(packet) < 32 or packet[0] != 0x45 or packet[9] != 17:
                continue
            path = self.tuples.get(packet[12:20])
            if not path or 42421 not in (int.from_bytes(packet[20:22], "big"),
                                         int.from_bytes(packet[22:24], "big")):
                continue
            n, direction = path
            prefix = n+"_"+direction
            self.stats[prefix+"_bytes"] += int.from_bytes(packet[2:4], "big")
            msg = packet[28:]
            if msg[:4] in (b"AXQ7", b"AXR3"):
                stamp = next(v for level, kind, v in control
                             if level == socket.SOL_SOCKET and kind == self.timestamp)
                sec, ns = struct.unpack("=qq" if len(stamp) == 16 else "=ii", stamp)
                at = sec+ns/1e9+self.clock_offset
            if msg[0] == 4:  # AXIS data frames, including any duplicate transmissions
                self.stats[prefix+"_data"] += 1
                # Only compare sealed prefixes seen at this switch. A copy
                # dropped upstream is not measurable here. Log totals only.
                while self.records and next(iter(self.records.values()))[0] + CHECK < now():
                    self.records.popitem(last=False)
                key = direction, msg[:32]
                prior = self.records.pop(key, None)
                if prior and prior[1] != n:
                    self.stats[prefix+"_copy_bytes"] += int.from_bytes(packet[2:4], "big")
                self.records[key] = now(), n
                if (int.from_bytes(packet[2:4], "big") > 1380 and
                        (int.from_bytes(packet[6:8], "big") & 0x3fff) == 0):
                    self.stats[prefix+"_large"] += 1
            elif msg.startswith(b"XMS1"):
                self.stats[prefix+"_size"] += 1
            elif len(msg) == 100 and msg.startswith(b"AXQ7"):
                self.sent = {k: t for k, t in self.sent.items() if at-t < CHECK}
                self.sent[n, direction, msg[4:36]] = at
                self.stats[prefix+"_checks"] += 1
            elif len(msg) == 68 and msg.startswith(b"AXR3"):
                rev = "ab" if direction == "ba" else "ba"
                sent = self.sent.pop((n, rev, msg[4:36]), None)
                if sent is not None and 0 <= at-sent < CHECK:
                    self.stats[n+"_"+rev+"_proved"] += 1
                    self.confirmed[n+"_"+rev] = at


def stop(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=4)
        except sp.TimeoutExpired:
            proc.kill()
            proc.wait()


def run(binary, mode):
    negative = mode == "--expect-single"
    if not __debug__ or os.geteuid() or any(
        os.readlink(f"/proc/self/ns/{kind}") == os.readlink(f"/proc/1/ns/{kind}") for kind in ("net", "mnt")
    ):
        raise SystemExit("requires root, assertions and private mount and network namespaces")
    assert len(cmd("ip", "-o", "link").splitlines()) == 1 and not cmd("ip", "-4", "route")
    os.umask(0o077)
    os.environ.update(LC_ALL="C", AXIS_HINT_MQTT="", AXIS_INVITE_STUN="",
                      AXIS_MESH_IPV4_ONLY="1", AXIS_MESH_USER="configured")
    cmd("mount", "--make-rprivate", "/")
    cmd("mount", "-t", "tmpfs", "tmpfs", "/run")
    for name in ("/run/netns", "/run/axis"):
        Path(name).mkdir()
    cmd("ip", "link", "add", "sw", "type", "bridge")
    cmd("ip", "link", "set", "sw", "up")

    def launch(node, name, *args):
        with (root/name).open("w") as log:
            proc = sp.Popen(inside(node, *args), stdout=log, stderr=sp.STDOUT)
        stack.callback(stop, proc)
        return proc

    def wait(test, timeout=LEASE):
        end = now()+timeout
        while not test():
            if now() >= end:
                raise TimeoutError("lab checkpoint")
            time.sleep(.02)

    def uplink(n):
        dev = "main0" if n == "r" else "aux0"
        src = SRC[n]
        gw = src[:-1]+"1"
        cmd("ip", "link", "add", dev, "netns", "a", "type", "veth", "peer", "edge", "netns", n)
        ip(n, "addr", "add", gw+"/24", "dev", "edge")
        ip(n, "link", "set", "edge", "up")
        ip("a", "addr", "add", src+"/24", "dev", dev)
        ip("a", "link", "set", dev, "up")
        if n == "r":
            ip("a", "route", "add", "default", "via", gw, "dev", dev)
        else:
            # Never replace or add a second default route.
            ip("a", "route", "replace", DST+"/32", "via", gw, "dev", dev, "src", src, "table", "202")
            ip("a", "rule", "add", "priority", "201", "from", src, "lookup", "202")
            ip("a", "rule", "add", "priority", "202", "oif", dev, "lookup", "202")
            for selector in (("from", src), ("oif", dev)):
                assert "dev aux0" in ip("a", "route", "get", DST, *selector)

    def stamps():
        return [int(x) for x in mesh.log("stream").splitlines() if x.isdecimal()]

    def confirm_route():
        assert ip("a", "route", "show", "default") == default
        if mode in ("--exit", "--exit-move"):
            assert "dev axis0" in ip("a", "route", "get", DST)
            assert "dev main0" in ip("a","route","get",DST,"oif","main0")
            assert selected == (root/"a/exit-node").read_bytes()
            assert dns == (root/"test.dns").read_bytes()
        else:
            assert "dev main0" in ip("a", "route", "get", DST)
        assert all(p.poll() is None for p in (a, b, server, stream))

    def flowing(n, before):
        stats = wire.read()
        return all(stats[k] > before[k] for k in (n+"_ab_data", n+"_ba_data"))

    def add_aux():
        before = wire.read()
        mark = len(stamps())
        uplink("s")
        # A random request must have its own answer from B on S. An outbound
        # probe, or an unrelated inbound packet, is not evidence of readiness.
        try:
            wait(lambda: wire.read()["s_ab_proved"] > before["s_ab_proved"] and
                 now() - wire.confirmed["s_ab"] < CHECK)
        except TimeoutError:
            if not negative:
                raise
        wait(lambda: len(stamps()) >= mark+5 and flowing("r", before))
        confirm_route()
        delta = wire.read()-before
        emit(phase="added", wire=delta, original_tcp_echoes=len(stamps())-mark)
        assert bool(delta["s_ab_proved"]) != negative

    def failover():
        # Keep S data-only during the cut, shorter than the existing proof
        # deadline. A first proof obtained after R fails cannot pass this test.
        before = wire.read()
        frozen = now()
        gate("s", "add rule ip lab gate udp dport 42421 @th,64,8 4 counter accept\n"
                  "add rule ip lab gate udp sport 42421 @th,64,8 4 counter accept\n"
                  "add rule ip lab gate counter drop\n")
        try:
            gate("r", "add rule ip lab gate counter drop\n")
            cut = time.monotonic_ns()
            mark = len(stamps())
            wait(lambda: len(stamps()) >= mark+3 and flowing("s", before), max(0, frozen+CHECK-.1-now()))
        finally:
            gate("s")
        assert now()-frozen <= CHECK, "standby proof expired before thaw"
        confirm_route()
        assert dropped("r") > 0
        emit(phase="cut", first_echo_ms=(stamps()[mark]-cut)/1e6, wire=wire.read()-before)
        wait(lambda: len(stamps()) >= mark+12)
        gate("r")
        # Verify the original link is actually usable before removing S.
        wait(lambda: sp.run(inside("a", "ping", "-n", "-I", "main0", "-c1", "-W1", DST),
                            stdout=sp.DEVNULL, stderr=sp.DEVNULL, timeout=3).returncode == 0)
        ip("a", "link", "del", "aux0")
        for pref in ("201", "202"):
            ip("a", "rule", "del", "priority", pref)
        before, mark = wire.read(), len(stamps())
        wait(lambda: len(stamps()) >= mark+5 and flowing("r", before))
        confirm_route()
        emit(phase="returned", wire=wire.read()-before)
        add_aux()

    def watch(seconds):
        until = now()+seconds
        while now() < until:
            wire.read()
            time.sleep(.02)
        confirm_route()

    def lose_check():
        # Exercise multiple refresh cycles before dropping exactly one A -> B
        # AXQ7, upstream of B's capture. Leave B's challenges and R intact.
        watch(LEASE)
        before = wire.read()
        wait(lambda: wire.read()["s_ab_proved"] > before["s_ab_proved"])
        last = wire.confirmed["s_ab"]
        gate("s", f"add rule ip lab gate ip saddr {SRC['s']} ip daddr {DST} "
             "udp dport 42421 udp length 108 @th,64,32 0x41585137 counter drop\n")
        try:
            wait(lambda: dropped("s") > 0, NOTICE+CHECK)
            lost = dropped("s")
        finally:
            gate("s")
        assert lost == 1, lost
        # In the uncorrected scheduler the proof expires at NOTICE + CHECK,
        # and the next attempt comes at 2 * NOTICE. Cut inside that gap.
        watch(last + NOTICE + CHECK + .15 - now())
        elapsed = now()-last
        assert NOTICE+CHECK < elapsed < 2*NOTICE, elapsed
        emit(phase="lost-check", dropped=lost, since_previous_proof_s=round(elapsed, 3),
             refreshed=wire.confirmed["s_ab"] > last, wire=wire.read()-before)

    def move_exit():
        nonlocal default
        # A bound packet must still be able to reach B through R when S
        # replaces it as the physical default. This is not a second default.
        ip("a", "route", "add", DST+"/32", "via", SRC["r"][:-1]+"1",
           "dev", "main0", "src", SRC["r"], "table", "201")
        ip("a", "rule", "add", "priority", "199", "from", SRC["r"], "lookup", "201")
        ip("a", "rule", "add", "priority", "200", "oif", "main0", "lookup", "201")
        for old, new, dev in (("r", "s", "aux0"), ("s", "r", "main0")):
            # Wait for a fresh check on the next physical interface before
            # changing its role. The old path stays present but cannot carry us.
            before = wire.read()
            key = new+"_ab_proved"
            wait(lambda: wire.read()[key] > before[key] and now()-wire.confirmed[new+"_ab"] < CHECK)
            mark = len(stamps())
            start = time.monotonic_ns()
            gw = SRC[new][:-1]+"1"
            ip("a", "route", "replace", "default", "via", gw, "dev", dev)
            default = ip("a", "route", "show", "default")
            assert f"via {gw} dev {dev}" in default and len(default.splitlines()) == 1
            gate(old, "add rule ip lab gate counter drop\n")
            try:
                cut = len(stamps())
                before = wire.read()
                wait(lambda: len(stamps()) >= cut+5 and flowing(new, before))
                for i, node in enumerate("ab"):
                    cmd(*inside(node, "ping", "-n", "-c2", "-W1", "-I", pair[i], pair[1-i]))
                cmd(*inside("a", sys.executable, "-B", "-c", r"""
import os, socket, sys
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
    s.settimeout(3)
    s.connect((sys.argv[1], 53))
    q = os.urandom(2) + bytes.fromhex("010000010000000000000000020001")
    s.send(q)
    r = s.recv(512)
    assert r[:8] == q[:2]+bytes.fromhex("818000010001") and r[12:17] == q[12:]
""", pair[1]))
                confirm_route()
                emit(phase="exit-move", physical=dev, dns_reply=True,
                     first_confirmed_echo_ms=(stamps()[cut]-start)/1e6,
                     original_tcp_echoes=len(stamps())-mark, wire=wire.read()-before)
            finally:
                gate(old)

    def small():
        # Use path_service's checked bulk exchange in the reverse direction.
        # Its listener must not replace the original 1024-byte TCP stream.
        worker = """
import sys
sys.path.insert(0, sys.argv[1])
import path_service as lab
lab.PORT += 1
lab.RAW = (sys.argv[2], sys.argv[3])
if sys.argv[4] == 'serve':
    lab.serve(sys.argv[5])
else:
    lab.bulk(tuple(sys.argv[5:]))
"""
        argv = (sys.executable, "-B", "-c", worker, TRAFFIC.parent, DST, SRC["r"])
        listener = launch("a", "large.log", *argv, "serve", pair[0])
        wait(lambda: "ready" in mesh.log("large"))

        def large_ping():
            return sp.run(inside("a", "ping", "-n", "-M", "do", "-s", "1392", "-c1", "-W1", pair[1]),
                          stdout=sp.DEVNULL, stderr=sp.DEVNULL, timeout=3).returncode == 0

        # Make the active path's size requirement known before the cut.
        # Keep the large datagrams flowing during size discovery as well.
        assert large_ping()
        watch(NOTICE + CHECK)
        probes = wire.read()["s_ba_size"]
        assert probes > 0
        watch(NOTICE + CHECK)
        assert wire.read()["s_ba_size"] == probes, "size checks outlived large traffic"
        emit(phase="idle-size", warmup_probes=probes, extra_probes=0)
        gate("r", "add rule ip lab gate counter drop\n")
        for stage in ("limited", "restored"):
            start = now()
            before, mark = wire.read(), len(stamps())
            if stage == "restored":
                gate("s")
            wait(lambda: len(stamps()) >= mark+3 and flowing("s", before))
            wait(large_ping)
            ready = now()-start
            if stage == "restored":
                wait(lambda: large_ping() and all(wire.read()[k] > before[k]
                     for k in ("s_ab_large", "s_ba_large")))
            result = json.loads(sp.check_output(inside("b", *argv, "bulk", pair[1], pair[0]),
                                                text=True, timeout=30))
            delta = wire.read()-before
            confirm_route()
            emit(phase="small-"+stage, df_1392_s=round(ready, 3), wire=delta,
                 original_tcp_echoes=len(stamps())-mark, dropped=dropped("s"), **result)
            assert listener.poll() is None and dropped("r") > 0
            assert result["tcp_bytes"] == 1 << 20 and result["udp_1392"] == result["udp_64"] == 3
            if stage == "limited":
                assert dropped("s") > 0, "no oversize UDP packet hit the limit"
        gate("r")

    def slow():
        # Apply one-way delay on each router *after* admission. Each round
        # trip crosses one delayed egress. Neither path should lose packets.
        for n, delay in (("r", "400ms"), ("s", "410ms")):
            cmd(*inside(n, "tc", "qdisc", "replace", "dev", "field0", "root", "netem", "delay", delay))
        for n in "rs":
            reply = cmd(*inside("a", "ping", "-n", "-c1", "-W3", "-I", SRC[n], DST))
            rtt = float(re.search(r"time[=<]([\d.]+)", reply)[1])
            assert rtt > 350, (n, rtt)
            emit(path=n, physical_rtt_ms=rtt)

        def switches():
            return {n: mesh.log(n).count("verified alternate uplink active") for n in "ab"}

        # Exclude convergence and any old estimates from the stability window.
        watch(LEASE)
        initial, before, mark = switches(), wire.read(), len(stamps())
        watch(LEASE)
        moves = {n: value-initial[n] for n, value in switches().items()}
        delta = wire.read()-before
        progress = len(stamps())-mark
        emit(phase="slow-steady", seconds=LEASE, warmup_switches=initial,
             switches=moves, original_tcp_echoes=progress, wire=delta)
        assert progress >= 3, "original TCP stopped advancing"
        assert any(delta[n+"_ab_proved"] for n in "rs"), "no live alternative during observation"
        assert max(moves.values()) <= 1, "repeated path switching without loss"

    with ExitStack() as stack:
        root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        for n in "abrs":
            cmd("ip", "netns", "add", n)
            stack.callback(cmd, "ip", "netns", "del", n)
            (root/(n+"-run")).mkdir()
            ip(n, "link", "set", "lo", "up")
            if n in "rs":
                cmd(*inside(n, "sysctl", "-qw", "net.ipv4.ip_forward=1"))
                cmd(*inside(n, "nft", "add", "table", "ip", "lab"))
                cmd(*inside(n, "nft", "add", "chain", "ip", "lab", "gate",
                            "{ type filter hook forward priority filter; policy accept; }"))
            if n != "a":
                cmd("ip", "link", "add", n+"0", "type", "veth", "peer", "field0", "netns", n)
                cmd("ip", "link", "set", n+"0", "master", "sw")
                cmd("ip", "link", "set", n+"0", "up")
                ip(n, "link", "set", "field0", "up")
                ip(n, "addr", "add", (DST if n == "b" else GW[n])+"/24", "dev", "field0")
        cmd(*inside("a", "sysctl", "-qw", "net.ipv4.conf.all.rp_filter=0", "net.ipv4.conf.default.rp_filter=0"))
        # Keep the first uplink preferable while both are available.
        cmd(*inside("s", "tc", "qdisc", "add", "dev", "field0", "root", "netem", "delay", "10ms"))
        uplink("r")
        for n in "rs":
            ip("b", "route", "add", SRC[n]+"/32", "via", GW[n])
        ip("b", "route", "add", "default", "via", GW["r"])
        default = ip("a", "route", "show", "default")
        wire = Wire(stack)
        mesh = Managed(binary, root, inside, launch, wait)
        mesh.run("b", "create", root/"net", data="fixture\n")
        b = mesh.tunnel("b", "connect")
        wait(lambda: "Signed peer routes ready" in mesh.log("b"))
        a = mesh.enroll("a", "b")
        pair = [mesh.address(n) for n in "ab"]
        if mode in ("--exit", "--exit-move"):
            from exit_routes import resolver_tools, start_exit_dns
            os.environ.update(PATH=str(resolver_tools(root))+os.pathsep+os.environ["PATH"],
                              AXIS_TEST_DNS=str(root/"test.dns"))
            start_exit_dns(launch, "b")
            wait(lambda: "ready" in mesh.log("dns"))
            mesh.run("b","set-exit",pair[1],DST,data="fixture\n")
            wait(lambda: any(r["exit"] and r["ip"]==pair[1] for r in mesh.members("a")))
            stop(a)
            mesh.run("a","exit",pair[1])
            a = mesh.tunnel("a","connect")
            wait(lambda: "Routing IPv4 and system DNS via "+pair[1] in mesh.log("a"))
            selected = (root/"a/exit-node").read_bytes()
            dns = (root/"test.dns").read_bytes()
            assert pair[1].encode() in dns
            emit(exit_selected=True)
        wait(lambda: sp.run(inside("a", "ping", "-n", "-c1", "-W1", pair[1]),
                            stdout=sp.DEVNULL, stderr=sp.DEVNULL, timeout=3).returncode == 0)
        server = launch("b", "server.log", sys.executable, "-B", TRAFFIC, "server", *pair)
        wait(lambda: "ready" in mesh.log("server"))
        stream = launch("a", "stream.log", sys.executable, "-B", TRAFFIC, "client", *pair, "--rekey")
        pings = {n: launch(n, n+"-ping.log", "ping", "-n", "-q", "-i", ".05", pair[1-i])
                 for i, n in enumerate("ab")}
        wait(lambda: len(stamps()) >= 10)
        emit(phase="single", wire=wire.read())
        if mode == "--small":
            gate("s", "add rule ip lab gate ip protocol udp ip length > 1380 counter drop\n")
        add_aux()
        if negative:
            emit(baseline="no completed secondary proof, primary TCP still active")
            return

        if mode == "--lose-check":
            lose_check()

        if mode == "--slow":
            slow()
        elif mode == "--exit-move":
            move_exit()
        elif mode == "--small":
            small()
        else:
            failover()
        losses = {}
        for n, p in pings.items():
            p.send_signal(signal.SIGINT)
            p.wait(timeout=3)
            info = re.search(r"(\d+) packets transmitted, (\d+) (?:packets )?received", mesh.log(n+"-ping"))
            assert info and 0 < int(info[2]) <= int(info[1])
            losses[n] = {"sent": int(info[1]), "received": int(info[2]), "lost": int(info[1])-int(info[2])}
        ts = stamps()
        confirm_route()
        emit(tcp_echoes=len(ts), tcp_bytes_each_way=1024*len(ts),
             max_gap_ms=max(t-s for s, t in zip(ts, ts[1:]))/1e6,
             ping=losses, wire_at_b=wire.read())


if __name__ == "__main__":
    if len(sys.argv) < 2 or sys.argv[2:] not in ([], ["--expect-single"], ["--lose-check"], ["--slow"], ["--exit"],
                                                   ["--exit-move"], ["--small"]):
        raise SystemExit(__doc__)
    run(Path(sys.argv[1]).resolve(strict=True), sys.argv[2] if len(sys.argv) > 2 else "")
