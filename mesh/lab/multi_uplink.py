# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Two private IPv4 uplinks to the same peer. Run in a fresh Linux lab:
sudo unshare -m -n --propagation private python3 -B mesh/lab/multi_uplink.py ./build/xtrim
Append --expect-single for the pre-multipath binary (5c506d0), --lose-check
for one missed standby probe or --slow for two links above 350 ms RTT.
Use --exit-move to replace the underlying default twice with an exit selected,
or --small to limit the standby before cutting the primary.
Use --loss to lose one primary check while carrying traffic, --rejoin to
recreate the second NIC at a changed and a reused IP, or --single with
XTRIM_FLOW_TEST=/path/to/flow-test to use the Linux packet-flow host on B.
Use --alias-loss to repeat --loss with another address on the first NIC.
Use --mobile with the same variable for two packet-flow hosts, original
TCP and simulated bidirectional 20 ms media. Use --download for one file
transfer on the two native endpoints without reconnecting.
Use --exit-ice to force host ICE through R while the chosen exit owns
the remote host's IPv4 route. No secondary uplink is provided in that mode.
Use --cold-aux for a fresh start with no default route and only S available,
or --expect-cold-blocked for the 474d065 negative control.
Use --two-addresses for two signed peer addresses on different uplinks,
or --expect-two-blocked for the 474d065 negative control.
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
OTHER = "172.23.43.9"  # B's optional second signed transport hint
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
        self.stats = Counter()
        self.addresses()

    def addresses(self):
        self.tuples, self.sent, self.records = {}, {}, OrderedDict()
        self.confirmed.clear()
        for n, host in SRC.items():
            a, b = socket.inet_aton(host), socket.inet_aton(DST)
            self.tuples[a+b], self.tuples[b+a] = (n, "ab"), (n, "ba")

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
            if direction == "ba" and int.from_bytes(packet[20:22], "big") != 42421:
                self.stats["b_other_source_port"] += 1
            if msg[0] == 4 or msg[:4] in (b"AXQ7", b"AXR3"):
                stamp = next(v for level, kind, v in control
                             if level == socket.SOL_SOCKET and kind == self.timestamp)
                sec, ns = struct.unpack("=qq" if len(stamp) == 16 else "=ii", stamp)
                at = sec+ns/1e9+self.clock_offset
            if msg[0] == 4:  # AXIS data frames, including any duplicate transmissions
                self.stats[prefix+"_data"] += 1
                # Only compare sealed prefixes seen at this switch. A copy
                # dropped upstream is not measurable here. Log totals only.
                while self.records and next(iter(self.records.values()))[0] + CHECK < at:
                    self.records.popitem(last=False)
                key = direction, msg[:32]
                prior = self.records.pop(key, None)
                if prior and prior[1] != n:
                    self.stats[prefix+"_copy_bytes"] += int.from_bytes(packet[2:4], "big")
                self.records[key] = at, n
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
    dual_hint = mode in ("--two-addresses", "--expect-two-blocked")
    if mode == "--three":
        SRC["t"], GW["t"] = "172.23.44.2", "172.23.43.4"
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
        dev = {"r":"main0", "s":"aux0", "t":"third0"}[n]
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
            table = "202" if n == "s" else "204"
            for dest in ((DST, OTHER) if dual_hint else (DST,)):
                ip("a", "route", "replace", dest+"/32", "via", gw, "dev", dev, "src", src, "table", table)
            ip("a", "rule", "add", "priority", str(int(table)-1), "from", src, "lookup", table)
            ip("a", "rule", "add", "priority", table, "oif", dev, "lookup", table)
            for selector in (("from", src), ("oif", dev)):
                assert "dev "+dev in ip("a", "route", "get", DST, *selector)

    def stamps():
        return [int(x) for x in mesh.log("stream").splitlines() if x.isdecimal()]

    def confirm_route():
        assert ip("a", "route", "show", "default") == default
        if mode in ("--exit", "--exit-move", "--exit-ice"):
            assert "dev axis0" in ip("a", "route", "get", DST)
            assert "dev main0" in ip("a","route","get",DST,"oif","main0")
            assert selected == (root/"a/exit-node").read_bytes()
            assert dns == (root/"test.dns").read_bytes()
        elif mode == "--mobile":
            dev = default.split(" dev ")[1].split()[0]
            assert "dev "+dev in ip("a", "route", "get", DST)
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
            def reciprocal():
                after = wire.read()
                return all(after[key+"_proved"] > before[key+"_proved"] and
                           now()-wire.confirmed[key] < CHECK for key in ("s_ab", "s_ba"))
            wait(reciprocal)
        except TimeoutError:
            if not negative:
                raise
        wait(lambda: len(stamps()) >= mark+5 and flowing("r", before))
        confirm_route()
        delta = wire.read()-before
        emit(phase="added", wire=delta, original_tcp_echoes=len(stamps())-mark)
        assert bool(delta["s_ab_proved"]) != negative

    def three_links():
        uplink("t")
        # Require both reciprocal proofs before denying two links. In each
        # round keep the original application stream, even on the way back.
        for survivor in "str":
            before = wire.read()
            for n in routers:
                gate(n)
            def warm():
                counters = wire.read()
                return all((flowing(n,before) or all(counters[n+d+"_proved"] > before[n+d+"_proved"]
                            and now()-wire.confirmed[n+d] < NOTICE+CHECK for d in ("_ab","_ba")))
                           for n in routers)
            wait(warm)
            blocked = [n for n in routers if n != survivor]
            for n in blocked:
                gate(n, "add rule ip lab gate counter drop\n")
            cut = time.monotonic_ns()
            before, mark = wire.read(), len(stamps())
            # Prove both gates independently of the scheduler. It may
            # already be sending all its payload on the surviving link.
            cmd(*inside("a",sys.executable,"-c", """
import socket, sys
for source in sys.argv[2:]:
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as probe:
        probe.bind((source,0))
        probe.sendto(b'lab gate check',(sys.argv[1],42421))
""",DST,*(SRC[n] for n in blocked)))
            wait(lambda: len(stamps()) >= mark+8 and flowing(survivor,before)
                 and all(dropped(n)>0 for n in blocked))
            ts = [t for t in stamps()[mark:] if t >= cut]
            assert len(ts) >= 8
            confirm_route()
            emit(phase="only-"+survivor, first_echo_ms=(ts[0]-cut)/1e6,
                 original_tcp_echoes=len(ts), wire=wire.read()-before)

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
        remove_aux()
        before, mark = wire.read(), len(stamps())
        wait(lambda: len(stamps()) >= mark+5 and flowing("r", before))
        confirm_route()
        emit(phase="returned", wire=wire.read()-before)
        add_aux()

    def remove_aux():
        ip("a", "link", "del", "aux0")
        for pref in ("201", "202"):
            ip("a", "rule", "del", "priority", pref)

    def rejoin():
        original = SRC["s"]
        for address in ("172.23.42.3", original):
            remove_aux()
            mark = len(stamps())
            wait(lambda: len(stamps()) >= mark+5)
            ip("b", "route", "del", SRC["s"]+"/32")
            SRC["s"] = address
            ip("b", "route", "add", address+"/32", "via", GW["s"])
            wire.read()
            wire.addresses()
            emit(phase="rejoin", reused=address == original)
            add_aux()
            failover()

    def primary_loss():
        # Lose one A -> B reachability check, never block primary payloads.
        # The same sealed record must traverse both paths before any switch.
        def moves():
            return sum(mesh.log(n).count("verified alternate uplink active") for n in "ab")

        watch(NOTICE)
        if mode == "--alias-loss":
            # A second address on the same NIC answers more recently.
            # Make sure a copy still goes out the independent interface.
            SRC["alias"] = "172.23.41.3"
            wire.addresses()
            wait(lambda: wire.read() and "s_ab" in wire.confirmed)
            ip("a", "addr", "add", SRC["alias"]+"/24", "dev", "main0")
            wait(lambda: wire.read() and "alias_ab" in wire.confirmed)
            assert wire.confirmed["alias_ab"] > wire.confirmed["s_ab"]
            assert "dev main0" in ip("a","route","get",DST,"from",SRC["alias"])
        initial, before, mark = moves(), wire.read(), len(stamps())
        gate("r", f"add rule ip lab gate ip saddr {SRC['r']} ip daddr {DST} "
             "udp dport 42421 udp length 44 @th,64,32 0x41585033 counter drop\n")
        try:
            wait(lambda: dropped("r") > 0, NOTICE+CHECK)
            lost = dropped("r")
        finally:
            gate("r")
        assert lost == 1, lost
        watch(CHECK)
        burst = wire.read()-before
        before = wire.read()
        watch(NOTICE)
        settled = wire.read()-before
        emit(phase="primary-loss", dropped=lost, burst=burst, settled=settled,
             original_tcp_echoes=len(stamps())-mark, switches=moves()-initial)
        assert burst["s_ab_copy_bytes"] > 0 and burst["r_ab_data"] > burst["s_ab_data"]
        assert not burst["alias_ab_copy_bytes"]
        assert not settled["s_ab_copy_bytes"] and not settled["r_ab_copy_bytes"]
        assert moves() == initial and len(stamps()) >= mark+5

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

    def exit_traffic():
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

    def exit_ice_gate(ice):
        # A and B have one physical address apiece. Count actual AXIS data
        # separately from STUN, ICE keepalives and fixed-port reachability.
        rules = []
        if ice:
            rules += ["udp sport 42421 counter drop", "udp dport 42421 counter drop"]
        ports = "1024-65535" if ice else "42421"
        allowed = f"udp sport {ports} udp dport {ports}"
        for src, dst in ((SRC["r"], DST), (DST, SRC["r"])):
            rules.append(f"ip saddr {src} ip daddr {dst} {allowed} @th,64,8 4 counter accept")
        rules += [allowed+" counter accept", "counter drop"]
        gate("r", "".join("add rule ip lab gate "+rule+"\n" for rule in rules))

    def count_rules(n, table, chain):
        data = json.loads(cmd(*inside(n, "nft", "-j", "list", "chain", "ip", table, chain)))
        return [field["counter"]["packets"] for row in data["nftables"]
                for field in row.get("rule", {}).get("expr", []) if "counter" in field]

    def two_addresses():
        # The normal hint and the separately signed endpoint are independent
        # of the local NIC. Only the lab routers decide which pair works now.
        for n in "rs":
            left, right = socket.inet_aton(SRC[n]), socket.inet_aton(OTHER)
            wire.tuples[left+right] = (n+"2", "ab")
            wire.tuples[right+left] = (n+"2", "ba")

        def permit(n, remote, data_only=False):
            rules = []
            for src, dst in ((SRC[n], remote), (remote, SRC[n])):
                match = f"ip saddr {src} ip daddr {dst} udp sport 42421 udp dport 42421"
                # Do not let B reveal the second address before A tries it.
                if src == remote and remote == OTHER:
                    match += " ct direction reply ct state established"
                rules.append(match+" @th,64,8 4 counter accept")
                if not data_only:
                    rules.append(match+" counter accept")
            # The separate bare ping checks both paths without opening UDP.
            rules += ["ip protocol icmp accept", "counter drop"]
            gate(n, "".join("add rule ip lab gate "+rule+"\n" for rule in rules))

        def verify(current, target):
            before, mark = wire.read(), len(stamps())

            def warm():
                after = wire.read()
                return all(after[target+d+"_proved"] > before[target+d+"_proved"]
                           and now()-wire.confirmed[target+d] < NOTICE+CHECK for d in ("_ab", "_ba"))

            wait(warm, 2*LEASE)
            wait(lambda: flowing(current, before) and len(stamps()) >= mark+5)
            confirm_route()
            emit(phase="preverified", active=current, alternate=target, wire=wire.read()-before)

        def only(n, remote):
            blocked = "s" if n == "r" else "r"
            name = n+"2" if remote == OTHER else n
            # Freeze new checks during the cut. A warm path must already
            # carry the established TCP stream in both directions.
            frozen = now()
            permit(n, remote, True)
            try:
                gate(blocked, "add rule ip lab gate counter drop\n")
                mark, before = len(stamps()), wire.read()
                wait(lambda: len(stamps()) >= mark+3 and flowing(name, before), max(0, frozen+CHECK-.1-now()))
            finally:
                permit(n, remote)
            assert now()-frozen < CHECK
            # Keep the cut beyond the old direct proof, then check the wire
            # and the end-to-end application independently.
            watch(CHECK)
            wait(lambda: len(stamps()) >= mark+12)
            for i, node in enumerate("ab"):
                cmd(*inside(node, "ping", "-n", "-c2", "-W1", "-I", pair[i], pair[1-i]))
            ab, _, ba, _, _ = count_rules(n, "lab", "gate")
            assert ab and ba and dropped(blocked), (ab, ba, blocked)
            confirm_route()
            emit(phase="single-uplink", local=SRC[n], remote=remote, tcp_echoes=len(stamps())-mark,
                 forwarded_ab=ab, forwarded_ba=ba, wire=wire.read()-before)

        permit("r", DST)
        permit("s", OTHER)
        ip("b", "addr", "add", OTHER+"/24", "dev", "field0")
        before, mark = wire.read(), len(stamps())
        uplink("s")
        for dest in (DST, OTHER):
            for dev in ("main0", "aux0"):
                assert "dev "+dev in ip("a", "route", "get", dest, "oif", dev)
                cmd(*inside("a", "ping", "-n", "-c1", "-W1", "-I", dev, dest))
        if mode == "--expect-two-blocked":
            watch(LEASE+CHECK)
            delta = wire.read()-before
            counts = count_rules("s", "lab", "gate")
            assert len(stamps()) >= mark+5 and flowing("r", before)
            assert counts[-1] and not any(counts[:-1]) and not delta["s2_ab_proved"], (counts, delta)
            emit(phase="second-hint-untried", blocked_on_s=counts[-1], wire=delta)
            # Same live processes, same S, but let it reach the first address.
            permit("s", DST)
            verify("r", "s")
            only("s", DST)
            return

        verify("r", "s2")
        only("s", OTHER)
        # R now reaches the *other* address. Neither NIC is tied forever to
        # its first usable endpoint; the topology changes without a rejoin.
        permit("r", OTHER)
        verify("s2", "r2")
        only("r", OTHER)

    def cold_aux():
        nonlocal a, b
        # The roster and the old process could only have learned R. S does
        # not exist on A until both clients have finished enrollment and quit.
        def paired():
            return all(set(mesh.handshakes(n)) == {pair[1-i]} for i, n in enumerate("ab"))

        wait(paired)
        stop(a)
        stop(b)
        uplink("s")
        ip("a", "route", "del", "default")
        if mode == "--sole-aux":
            ip("a","addr","del",SRC["r"]+"/24","dev","main0")
        gate("r", "add rule ip lab gate counter drop\n")

        def route_control():
            assert not ip("a", "route", "show", "default")
            lookup = sp.run(("ip", "-n", "a", "route", "get", DST),
                            capture_output=True, text=True, timeout=3)
            assert lookup.returncode and "unreachable" in lookup.stderr.lower(), lookup
            assert "dev aux0" in ip("a", "route", "get", DST, "oif", "aux0")

        route_control()
        # Check the physical link before starting either Mesh. This ICMP
        # exchange cannot open a UDP flow or teach either process a new hint.
        cmd(*inside("a", "ping", "-n", "-c2", "-W1", "-I", "aux0", DST))
        # Only A's first authenticated path request can open a flow through S.
        # The firewall checks shape and direction; Mesh checks the actual proof.
        fixed = "udp sport 42421 udp dport 42421"
        outgoing = f"ip saddr {SRC['s']} ip daddr {DST} {fixed}"
        incoming = f"ip saddr {DST} ip daddr {SRC['s']} {fixed}"
        rules = [f"{outgoing} udp length 108 @th,64,32 {kind} counter accept"
                 for kind in ("0x41585136", "0x41585137")]  # AXQ6, AXQ7
        rules += [f"{outgoing} ct state established counter accept",
                  f"{incoming} ct direction reply ct state established counter accept", "counter drop"]
        gate("s", "".join("add rule ip lab gate "+rule+"\n" for rule in rules))
        b = mesh.tunnel("b", "connect")
        wait(lambda: "Signed peer routes ready" in mesh.log("b") and dropped("r") > 0)
        assert not any(count_rules("s", "lab", "gate")[:-1])
        before = wire.read()
        start = now()
        a = mesh.tunnel("a", "connect")
        wait(lambda: "Signed peer routes ready" in mesh.log("a"))
        if mode == "--expect-cold-blocked":
            # Observe a full retry cycle. Then rescue the same processes
            # over R, so a broken binary or bad enrollment cannot pass.
            end = now()+LEASE+CHECK
            while now() < end:
                assert a.poll() is None and b.poll() is None
                assert not any(mesh.handshakes(n) for n in "ab")
                time.sleep(.2)
            route_control()
            counts = count_rules("s", "lab", "gate")
            assert not any(counts[:-1]), counts
            emit(phase="cold-blocked", seconds=round(now()-start, 3), s_rules=counts, r_drops=dropped("r"))
            gate("s", "add rule ip lab gate counter drop\n")
            exit_ice_gate(False)  # fixed UDP only on R
            ip("a", "route", "add", "default", "via", SRC["r"][:-1]+"1", "dev", "main0")
            start = now()
            before = wire.read()
            route = "r"
        else:
            route = "s"

        wait(paired, 2*LEASE)
        handshake = now()-start
        server = launch("b", "server.log", sys.executable, "-B", TRAFFIC, "server", *pair)
        wait(lambda: "ready" in mesh.log("server"))
        stream = launch("a", "stream.log", sys.executable, "-B", TRAFFIC, "client", *pair)
        echo = TRAFFIC.with_name("private_fallback.py")
        endpoints = [launch(n, n+"-datagrams.log", sys.executable, "-B", echo, "--echo", pair[i], pair[1-i])
                     for i, n in enumerate("ab")]

        def counts_udp():
            return {n: sum(line.split()[0].isdecimal() for line in mesh.log(n+"-datagrams").splitlines() if line)
                    for n in "ab"}

        wait(lambda: len(stamps()) >= 10 and min(counts_udp().values()) >= 5 and flowing(route, before))
        assert all(p.poll() is None for p in (a, b, server, stream, *endpoints)) and paired()
        if route == "s":
            route_control()
            q6, q7, ab, ba, _ = count_rules("s", "lab", "gate")
            assert q6+q7 > 0 and ab and ba and dropped("r") > 0
            emit(phase="only-aux", axq6=q6, axq7=q7, forwarded_ab=ab, forwarded_ba=ba, r_drops=dropped("r"))
        emit(phase="cold-"+route, handshake_s=round(handshake, 3), elapsed_s=round(now()-start, 3),
             tcp_echoes=len(stamps()), udp_echoes=counts_udp(), wire=wire.read()-before)
        if route == "s":
            # Keep the interfaces and routes untouched. After all proofs
            # lapse, only A can restart discovery on its non-default source.
            gate("s", "add rule ip lab gate counter drop\n")
            time.sleep(NOTICE+CHECK)
            assert dropped("s")
            mark, messages = len(stamps()), counts_udp()
            start = now()
            gate("s", "".join("add rule ip lab gate "+rule+"\n" for rule in (*rules[:2], "counter drop")))
            wait(lambda: sum(count_rules("s","lab","gate")[:2]) > 0, CHECK*2)
            gate("s", "".join("add rule ip lab gate "+rule+"\n" for rule in rules))
            wait(lambda: len(stamps()) >= mark+5 and all(counts_udp()[n] >= messages[n]+5 for n in "ab"))
            route_control()
            assert paired() and all(p.poll() is None for p in (a,b,server,stream,*endpoints))
            emit(phase="aux-only-recovery", elapsed_s=round(now()-start,3), tcp_echoes=len(stamps())-mark)

    def check_exit_ice():
        def direct():
            return all(any(peer["ip"] == pair[1-i] and peer.get("path") == "direct"
                           for peer in mesh.members(n)) for i, n in enumerate("ab"))

        def check(phase, ice=False):
            mark = len(stamps())
            # Outlast the old UDP path proof. No new connection is opened.
            watch(CHECK+NOTICE)
            wait(lambda: len(stamps()) >= mark+10 and direct())
            exit_traffic()
            assert direct()
            values = count_rules("r", "lab", "gate")
            assert len(values) == (6 if ice else 4), values
            ab, ba, control, other = values[-4:]
            blocked = sum(values[:2]) if ice else 0
            loops = {n: sum(count_rules(n, "outer_check", chain)[0] for chain in ("rx", "tx"))
                     for n in "ab"}
            emit(phase=phase, forwarded_data_ab=ab, forwarded_data_ba=ba, control=control,
                 blocked_fixed=blocked, blocked_other=other, outer_on_axis0=loops,
                 original_tcp_echoes=len(stamps())-mark, dns_reply=True, member_path="direct")
            assert ab and ba and not any(loops.values())
            if ice:
                assert blocked and all("ICE received ciphertext host to " in mesh.log(n) for n in "ab")

        check("fixed-before-ice")
        # The initial fixed-only policy forbade early ICE selection. Require
        # both peers to select their host path with the exit already installed.
        starts = {n: len(mesh.log(n)) for n in "ab"}
        gate("r", "add rule ip lab gate udp sport 1024-65535 udp dport 1024-65535 accept\n"
                  "add rule ip lab gate drop\n")
        wait(lambda: all("ICE selected " in mesh.log(n)[starts[n]:] for n in "ab"), 2*LEASE)
        confirm_route()
        exit_ice_gate(True)
        check("ice-only", True)
        exit_ice_gate(False)
        check("fixed-after-ice")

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
                exit_traffic()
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

        from path_service import df_payload
        payload = df_payload("a")
        def large_ping():
            return sp.run(inside("a", "ping", "-n", "-M", "do", "-s", str(payload), "-c1", "-W1", pair[1]),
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
            emit(phase="small-"+stage, df_payload=payload, df_ready_s=round(ready, 3), wire=delta,
                 original_tcp_echoes=len(stamps())-mark, dropped=dropped("s"), **result)
            assert listener.poll() is None and dropped("r") > 0
            assert result["tcp_bytes"] == 1 << 20 and result["udp_1392"] == result["udp_64"] == 3
            if stage == "limited":
                assert dropped("s") > 0, "no oversize UDP packet hit the limit"
        gate("r")

    def mobile():
        # 160-byte numbered frames at 20 ms intervals, sent independently in
        # both directions. This simulates media cadence, not a voice call.
        nonlocal default
        worker = """
import os, select, socket, struct, sys, time
local, remote, go, done = sys.argv[1:]
peer = (remote, 28002)
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
    s.bind((local, 28002))
    print("ready", flush=True)
    while not os.path.exists(go):
        time.sleep(.01)
    due, seq, drain = time.monotonic(), 0, None
    while True:
        t = time.monotonic()
        if drain is None and os.path.exists(done):
            drain = t + 1
        if drain is not None and t >= drain:
            break
        if drain is None and t >= due:
            s.sendto(struct.pack("!I", seq)*40, peer)
            print("tx", seq, time.monotonic_ns(), flush=True)
            seq += 1
            due = max(due+.02, t)  # never replay a long backlog of scheduled frames
        if select.select([s], [], [], max(0, (drain or due)-time.monotonic()))[0]:
            data, source = s.recvfrom(2048)
            stamp = time.monotonic_ns()
            assert source == peer and len(data) == 160 and data == data[:4]*40
            print("rx", int.from_bytes(data[:4], "big"), stamp, flush=True)
"""
        go, done = root/"go", root/"done"
        tasks = {n: launch(n, n+"-media.log", sys.executable, "-B", "-c", worker,
                           pair[i], pair[1-i], go, done) for i, n in enumerate("ab")}
        wait(lambda: all("ready" in mesh.log(n+"-media") for n in tasks))

        def events(n, kind):
            return [(int(row[1]), int(row[2])) for row in
                    (line.split() for line in mesh.log(n+"-media").splitlines())
                    if len(row) == 3 and row[0] == kind]

        def media_stage(label, route, before, start):
            mark = len(stamps())

            def fresh():
                assert all(t.poll() is None for t in tasks.values())
                if not flowing(route, before) or len(stamps()) < mark+3:
                    return False
                for src, dst in ("ab", "ba"):
                    sent = {q for q, t in events(src, "tx") if t >= start}
                    if len(sent.intersection(q for q, _ in events(dst, "rx"))) < 10:
                        return False
                return True

            wait(fresh)
            confirm_route()
            emit(phase=label, transport="flow-test", original_tcp_echoes=len(stamps())-mark,
                 wire=wire.read()-before)

        go.touch()
        media_stage("mobile-main", "r", wire.read(), time.monotonic_ns())
        uplink("s")
        watch(1)
        switches = []
        for route, dev in (("s", "aux0"), ("r", "main0")):
            before = wire.read()
            began = time.monotonic_ns()
            if route == "r":
                ip("a", "link", "set", "main0", "up")
                ip("a", "addr", "add", SRC["r"]+"/24", "dev", "main0")
            gateway = SRC[route][:-1]+"1"
            ip("a", "route", "replace", "default", "via", gateway, "dev", dev)
            if route == "s":
                ip("a", "addr", "del", SRC["r"]+"/24", "dev", "main0")
                ip("a", "link", "set", "main0", "down")
            else:
                remove_aux()
            start = time.monotonic_ns()
            default = ip("a", "route", "show", "default")
            assert f"via {gateway} dev {dev}" in default and len(default.splitlines()) == 1
            media_stage("mobile-"+dev, route, before, start)
            watch(1)
            switches.append((dev,began,time.monotonic_ns(),wire.read()-before))
        done.touch()
        for p in tasks.values():
            assert p.wait(timeout=4) == 0
        for src, dst in ("ab", "ba"):
            tx, rx = events(src, "tx"), events(dst, "rx")
            sent, received = {q for q, _ in tx}, {q for q, _ in rx}
            assert received and received <= sent and len(sent) == len(tx)
            gaps = [v-t for (_, t), (_, v) in zip(rx, rx[1:])]
            emit(simulated_udp=src+dst, cadence_ms=20, sent=len(tx), received=len(received),
                 lost=len(sent-received), duplicates=len(rx)-len(received),
                 max_gap_ms=max(gaps)/1e6, payload_bytes=160*len(received))
            assert len(received) == len(rx), "duplicate delivery to the application"
        for dev, began, end, counters in switches:
            directions = {}
            for src, dst in ("ab","ba"):
                sent = {q for q,t in events(src,"tx") if began <= t < end}
                rx = events(dst,"rx")
                arrivals = [t for q,t in rx if q in sent]
                # Include the gap that started before the interface moved.
                gaps = [v-t for (_,t),(_,v) in zip(rx,rx[1:]) if t < end and v >= began]
                assert arrivals and gaps
                directions[src+dst] = dict(sent=len(sent), lost=len(sent)-len(arrivals),
                                            first_fresh_ms=(min(arrivals)-began)/1e6,
                                            max_gap_ms=max(gaps)/1e6)
            emit(handoff=dev, directions=directions, duration_ms=(end-began)/1e6,
                 observed_copy_bytes=sum(v for k,v in counters.items() if k.endswith("_copy_bytes")),
                 energy_joules=None)  # Network namespaces cannot isolate a radio's battery use.

    def download():
        # Pace the sender so both transitions occur during one file. These
        # sizes control test duration only, not the application's rate.
        import filecmp
        source, target = root/"source.bin", root/"download.bin"
        block = 65536
        with source.open("wb") as f:
            for _ in range(256):
                f.write(os.urandom(block))
        worker = """
import socket, sys, time
role, ip, filename, block = sys.argv[1:]
address = ip, 28003
with socket.socket() as s:
    s.settimeout(30)
    if role == "serve":
        s.bind(address)
        s.listen(1)
        print("ready", flush=True)
        peer, _ = s.accept()
        s.close()
        with peer, open(filename, "rb") as f:
            peer.settimeout(15)
            while data := f.read(int(block)):
                peer.sendall(data)
                print(f.tell(), flush=True)
                time.sleep(.05)
    else:
        s.connect(address)
        with open(filename, "wb") as f, s.makefile("rb") as stream:
            while data := stream.read(int(block)):
                f.write(data)
                print(f.tell(), time.monotonic_ns(), flush=True)
"""
        sender = launch("b", "send.log", sys.executable, "-B", "-c", worker, "serve", pair[1], source, str(block))
        wait(lambda: "ready" in mesh.log("send"))
        receiver = launch("a", "receive.log", sys.executable, "-B", "-c", worker, "get", pair[1], target, str(block))

        def positions():
            return [tuple(map(int, line.split())) for line in mesh.log("receive").splitlines()
                    if re.fullmatch(r"\d+ \d+", line)]

        def progress(phase, route):
            mark, before = len(stamps()), wire.read()
            # Exclude any data already in flight, including one partially
            # queued block. Read at least two more sent after this cut.
            sent = max([0]+[int(x) for x in mesh.log("send").splitlines() if x.isdecimal()])

            def advanced():
                assert sender.poll() is None and receiver.poll() is None, "file ended before both handoffs"
                rows = positions()
                return flowing(route, before) and rows and rows[-1][0] >= sent+3*block and len(stamps()) >= mark+5
            wait(advanced)
            confirm_route()
            emit(phase=phase, queued_before=sent, received=positions()[-1][0], wire=wire.read()-before)

        progress("download-main", "r")
        gate("r", "add rule ip lab gate counter drop\n")
        progress("download-aux", "s")
        assert dropped("r") > 0
        watch(1)
        gate("r")
        remove_aux()
        progress("download-return", "r")
        def finished():
            wire.read()
            return sender.poll() is not None and receiver.poll() is not None
        wait(finished, 2*LEASE)
        assert sender.returncode == receiver.returncode == 0
        rows = positions()
        assert target.stat().st_size == source.stat().st_size and filecmp.cmp(source, target, shallow=False)
        assert rows[-1][0] == target.stat().st_size
        emit(phase="download-complete", connections=1, bytes=rows[-1][0], identical=True,
             max_block_gap_ms=max(v-t for (_, t), (_, v) in zip(rows, rows[1:]))/1e6)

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
        routers = "r" if mode == "--exit-ice" else "rst" if mode == "--three" else "rs"
        for n in "ab"+routers:
            cmd("ip", "netns", "add", n)
            stack.callback(cmd, "ip", "netns", "del", n)
            (root/(n+"-run")).mkdir()
            ip(n, "link", "set", "lo", "up")
            if n in routers:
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
        if "s" in routers:
            cmd(*inside("s", "tc", "qdisc", "add", "dev", "field0", "root", "netem", "delay", "10ms"))
        uplink("r")
        for n in routers:
            ip("b", "route", "add", SRC[n]+"/32", "via", GW[n])
        ip("b", "route", "add", "default", "via", GW["r"])
        default = ip("a", "route", "show", "default")
        wire = Wire(stack)
        mesh = Managed(binary, root, inside, launch, wait)
        mesh.run("b", "create", root/"net", *((OTHER,) if dual_hint else ()), data="fixture\n")
        if mode in ("--exit", "--exit-move", "--exit-ice"):
            # B already has a resolver on every address, as many servers do. Xtrim leaves port 53 to it.
            from exit_routes import resolver_tools, start_exit_dns
            start_exit_dns(launch, "b")
            wait(lambda: "ready" in mesh.log("dns"))
        b = mesh.tunnel("b", "connect")
        wait(lambda: "Signed peer routes ready" in mesh.log("b"))
        a = mesh.enroll("a", "b")
        pair = [mesh.address(n) for n in "ab"]
        if mode in ("--cold-aux", "--sole-aux", "--expect-cold-blocked"):
            cold_aux()
            return
        if mode in ("--single", "--mobile"):
            # Only enrollment used the CLI. Reuse each enrolled test home in
            # the real PacketFlow adapter with Linux TUN standing in for OS I/O.
            flow = Path(os.environ["XTRIM_FLOW_TEST"]).resolve(strict=True)

            def replace(n, proc, index):
                stop(proc)
                p = launch(n, n+".log", "sh", "-ec", 'exec "$1" "$2" </dev/null',
                           "flow", flow, root/n)
                wait(lambda: "routes "+pair[index] in mesh.log(n))
                ip(n, "addr", "add", pair[index]+"/32", "dev", "flow0")
                ip(n, "link", "set", "flow0", "mtu", "1420", "up")
                ip(n, "route", "add", pair[1-index]+"/32", "dev", "flow0")
                return p

            b = replace("b", b, 1)
            if mode == "--mobile":
                a = replace("a", a, 0)
        if mode in ("--exit", "--exit-move", "--exit-ice"):
            os.environ.update(PATH=str(resolver_tools(root))+os.pathsep+os.environ["PATH"],
                              AXIS_TEST_DNS=str(root/"test.dns"))
            mesh.run("b","set-exit",pair[1],DST,data="fixture\n")
            wait(lambda: any(r["exit"] and r["ip"]==pair[1] for r in mesh.members("a")))
            stop(a)
            mesh.run("a","exit",pair[1])
            options = ()
            if mode == "--exit-ice":
                stop(b)
                # Monitor both ends for an outer UDP packet escaping into
                # the inner interface. Member addresses and exit DNS differ.
                for n in "ab":
                    rules = ["add table ip outer_check"]
                    for chain, hook, iface in (("rx", "prerouting", "iifname"), ("tx", "output", "oifname")):
                        rules += [f"add chain ip outer_check {chain} {{ type filter hook {hook} priority raw; }}",
                                  f'add rule ip outer_check {chain} {iface} "axis0" '
                                  f'ip daddr {{ {SRC["r"]}, {DST} }} ip protocol udp counter']
                    cmd(*inside(n, "nft", "-f", "-"), data="\n".join(rules)+"\n")
                exit_ice_gate(False)
                options = ("--ice-net", "172.23.0.0/16")
                b = mesh.tunnel("b", "connect", *options)
                wait(lambda: "Signed peer routes ready" in mesh.log("b"))
            a = mesh.tunnel("a","connect", *options)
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
        if not dual_hint and mode not in ("--mobile", "--exit-ice"):
            add_aux()
        if negative:
            emit(baseline="no completed secondary proof, primary TCP still active")
            return

        if mode == "--lose-check":
            lose_check()

        if dual_hint:
            two_addresses()
        elif mode == "--mobile":
            mobile()
        elif mode == "--three":
            three_links()
        elif mode == "--download":
            download()
        elif mode in ("--loss", "--alias-loss"):
            primary_loss()
        elif mode == "--rejoin":
            rejoin()
        elif mode == "--slow":
            slow()
        elif mode == "--exit-ice":
            check_exit_ice()
        elif mode == "--exit-move":
            move_exit()
        elif mode == "--small":
            small()
        else:
            failover()
        if mode == "--single":
            stats = wire.read()
            assert stats["s_ba_proved"] and not stats["b_other_source_port"], stats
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
                                                   ["--exit-move"], ["--small"], ["--loss"], ["--rejoin"], ["--single"],
                                                   ["--mobile"], ["--download"], ["--exit-ice"], ["--three"],
                                                   ["--cold-aux"], ["--sole-aux"], ["--expect-cold-blocked"], ["--two-addresses"],
                                                   ["--alias-loss"], ["--expect-two-blocked"]):
        raise SystemExit(__doc__)
    run(Path(sys.argv[1]).resolve(strict=True), sys.argv[2] if len(sys.argv) > 2 else "")
