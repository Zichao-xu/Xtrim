# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Xtrim #49 and #50. Run each mode in a fresh isolated Linux lab:
sudo unshare -m -n --propagation private python3 -B mesh/lab/path_service.py ./build/xtrim --mtu
Repeat with --recovery (new traffic) and --passive (old TCP sockets alone).
Use --relay-mtu with nftables for cold relay startup and recovery.
Use --nested-mtu for the same path inside a private VXLAN.
Requires iproute2, tc netem, iputils ping, /dev/net/tun and Python 3.
"""
import json
import os
import select
import socket
import socketserver
import struct
import subprocess as sp
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from pathlib import Path
from time import monotonic as clock

from managed import Managed

SCRIPT = Path(__file__).resolve()
RAW = ("172.23.45.1", "172.23.45.2")
PORT = 28000
# The private field experiment changed only the bridge's port facing B.
NORMAL, NARROW = 1500, 1380
SIZES = (64, 1280, 1292, 1293, 1320, 1360, 1392)
OUTAGE = 18  # seconds, as in #50
WINDOW = 40  # observation window used by the roaming lab, not a performance target


def cmd(*args):
    return sp.check_output(args, text=True, timeout=30).strip()


def emit(**record):
    print(json.dumps(record, sort_keys=True), flush=True)


def serve(addr):
    class TCP(socketserver.BaseRequestHandler):
        def handle(self):
            try:
                while data := self.request.recv(65536):
                    self.request.sendall(data)
            except OSError:
                pass  # a short-lived fresh probe may already have closed

    class UDP(socketserver.BaseRequestHandler):
        def handle(self):
            data, sock = self.request
            sock.sendto(data, self.client_address)

    for host in (RAW[1], addr):
        for server, handler in ((socketserver.ThreadingTCPServer, TCP), (socketserver.UDPServer, UDP)):
            instance = server((host, PORT), handler)
            threading.Thread(target=instance.serve_forever, daemon=True).start()
    print("ready", flush=True)
    threading.Event().wait()


def observe():
    # B's physical ingress, before IP reassembly. Count only unfragmented
    # AXIS_MSG_DATA (4), excluding path probes, handshake traffic and raw echoes.
    with socket.socket(socket.AF_PACKET, socket.SOCK_DGRAM, socket.htons(0x0800)) as s:
        s.bind(("field0", 0x0800))
        print("ready", flush=True)
        while True:
            b = s.recv(80)
            h = (b[0] & 15) * 4
            size = int.from_bytes(b[2:4], "big")
            if (size > NARROW and b[9] == 17 and (int.from_bytes(b[6:8], "big") & 0x3fff) == 0
                    and b[12:20] == socket.inet_aton(RAW[0]) + socket.inet_aton(RAW[1])
                    and int.from_bytes(b[h+2:h+4], "big") == 42421 and b[h+8:h+9] == b"\x04"):
                print(size, flush=True)


def dial(pair, kind, timeout):
    s = socket.socket(socket.AF_INET, kind)
    try:
        s.settimeout(timeout)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE,
                     b"field0\0" if pair == RAW else b"axis0\0")
        s.bind((pair[0], 0))
        s.connect((pair[1], PORT))
        return s
    except BaseException:
        s.close()
        raise


def receive(s, sent):
    data = bytearray()
    while len(data) < len(sent):
        chunk = s.recv(len(sent)-len(data))
        if not chunk:
            raise EOFError("TCP closed before the complete echo")
        data.extend(chunk)
    assert data == sent, "TCP echo changed"


def exchange(pair, kind, size, timeout):
    msg = os.urandom(size)
    with dial(pair, kind, timeout) as s:
        s.sendall(msg)
        if kind == socket.SOCK_STREAM:
            receive(s, msg)
        else:
            assert s.recv(size + 1) == msg, "UDP echo changed"


def wire_bytes():
    row = json.loads(cmd("ip", "-j", "-s", "link", "show", "dev", "field0"))[0]
    stats = row.get("stats64") or row["stats"]
    return sum(stats[side]["bytes"] for side in ("rx", "tx"))


def bulk(pair):
    # Check both protocols even if one is broken. No retry for this TCP stream.
    result = {}
    before = wire_bytes()
    begin = clock()
    try:
        # Sixteen independent comparisons, all over one connection.
        # A successful handshake alone cannot pass this test.
        with dial(pair, socket.SOCK_STREAM, 8) as stream:
            result["tcp_bytes"] = 0
            for _ in range(16):
                msg = os.urandom(65536)
                stream.sendall(msg)
                receive(stream, msg)
                result["tcp_bytes"] += len(msg)
        result["tcp_ms"] = round((clock() - begin)*1000, 3)
    except OSError as error:
        result["tcp_error"] = str(error)
    result["wire_bytes"] = wire_bytes() - before
    for size in (64, 1392):
        hits = 0
        for _ in range(3):
            try:
                exchange(pair, socket.SOCK_DGRAM, size, 1)
                hits += 1
            except OSError:
                pass
        result[f"udp_{size}"] = hits
    emit(**result)


def recovery(pair, active):
    # Both controls lose the same physical egress. Each original stream
    # has an outstanding request, with its own kernel retransmission timer.
    pairs = {"mesh": pair, "direct": RAW}
    with ExitStack() as stack:
        old, sent = {}, {}
        for name, peers in pairs.items():
            s = old[name] = stack.enter_context(dial(peers, socket.SOCK_STREAM, WINDOW))
            msg = os.urandom(1024)
            s.sendall(msg)
            receive(s, msg)
            sent[name] = os.urandom(1024)
        cmd("tc", "qdisc", "add", "dev", "field0", "root", "netem", "loss", "100%")
        before = wire_bytes()
        down = clock()
        try:
            for name, s in old.items():
                s.sendall(sent[name])
            time.sleep(OUTAGE)
            drops = sum(row.get("drops", 0) for row in json.loads(
                cmd("tc", "-j", "-s", "qdisc", "show", "dev", "field0")) if row["kind"] == "netem")
            assert drops, "the outage did not drop traffic"
            assert not select.select(list(old.values()), [], [], 0)[0], "TCP replied or closed during outage"
        finally:
            cmd("tc", "qdisc", "del", "dev", "field0", "root")
        up = clock()
        # Linux TCP_INFO starts with 8 status bytes then tcpi_rto (us).
        timers = {}
        for name, stream in old.items():
            info = stream.getsockopt(socket.IPPROTO_TCP, socket.TCP_INFO, 12)
            timers[name] = {"backoff": info[4], "rto_ms": struct.unpack_from("=I", info, 8)[0]/1000}

        def existing(name):
            s = old[name]
            receive(s, sent[name])
            delay = clock()-up
            msg = os.urandom(1024)
            s.sendall(msg)
            receive(s, msg)
            return delay

        def fresh(peers, kind):
            while clock()-up < WINDOW:
                try:
                    exchange(peers, kind, 64, .3)
                    return clock()-up
                except OSError:
                    time.sleep(.05)
            raise TimeoutError("no new echo")

        with ThreadPoolExecutor(max_workers=6) as workers:
            jobs = {name+"_old_tcp": workers.submit(existing, name) for name in pairs}
            if active:
                for name, peers in pairs.items():
                    for suffix, kind in (("_udp", socket.SOCK_DGRAM), ("_new_tcp", socket.SOCK_STREAM)):
                        jobs[name+suffix] = workers.submit(fresh, peers, kind)
            delays = {}
            for name, job in jobs.items():
                try:
                    delays[name] = round(job.result(), 4)
                except (OSError, EOFError) as error:
                    delays[name] = str(error)
            emit(active=active, outage_s=round(up-down, 4), drops=drops, first_echo_s=delays,
                 wire_bytes=wire_bytes()-before, tcp_at_restore=timers)
            assert all(isinstance(v, float) and v <= WINDOW for v in delays.values()), delays
            if active:
                # On the zero-delay LAN a new flow must not wait for a
                # five-second backed-off probe. Allow one notice period.
                assert max(delays["mesh_udp"],delays["mesh_new_tcp"]) < 2, delays


def df_payload(node):
    # IPv4 and ICMP headers. A larger DF packet never reaches the tunnel.
    mtu = json.loads(cmd("ip", "-n", node, "-j", "link", "show", "dev", "axis0"))[0]["mtu"]
    assert 1280 <= mtu <= NORMAL, mtu
    return mtu - 28


def size_test(inside, mesh, pair, encapsulation):
    def pings(dst, size, count):
        result = sp.run(inside("a", "ping", "-n", "-q", "-M", "do", "-s", str(size),
                               "-i", ".1", "-c", str(count), "-W", "1", dst),
                        text=True, capture_output=True, timeout=5)
        line = next((s for s in result.stdout.splitlines() if "packets transmitted" in s), "")
        assert line.startswith(f"{count} packets transmitted"), (result.stdout, result.stderr)
        return int(line.split(",")[1].split()[0])

    payload = df_payload("a")
    sizes = sorted({size for size in SIZES if size < payload} | {payload})
    assert payload+28+32+28 > NARROW, "full data must reach the narrow bridge"
    ok = True
    for phase, limit in (("normal", NORMAL), ("narrow", NARROW), ("restored", NORMAL)):
        cmd("ip", "link", "set", "b0", "mtu", str(limit + encapsulation))
        assert f"mtu {limit+encapsulation} " in cmd("ip", "-o", "link", "show", "b0")
        for n in "ab":
            assert f"mtu {NORMAL} " in cmd("ip", "-n", n, "-o", "link", "show", "field0")
        previous = len(mesh.log("frames").splitlines())
        start = clock()
        # Allow a few seconds for the first large probe to expose the change.
        while clock()-start < 6:
            if pings(pair[1], payload, 1) and (limit == NARROW or
                    len(mesh.log("frames").splitlines()) > previous):
                break
            time.sleep(.1)
        warmup = clock()-start
        control = pings(RAW[1], SIZES[-1], 3)
        hits = {size: pings(pair[1], size, 3) for size in sizes}
        result = json.loads(cmd(*inside("a", sys.executable, "-B", SCRIPT, "bulk", *pair)))
        frames = list(map(int, mesh.log("frames").splitlines()[previous:]))
        emit(phase=phase, bridge_mtu=limit + encapsulation, encapsulation=encapsulation,
             warmup_s=round(warmup, 3), direct_df_1392=control,
             mesh_df=hits, attempts=3, large_outer_data=len(frames), largest=max(frames, default=None),
             **result)
        # Linux bridge ports may admit a few extra bytes for a VLAN tag.
        # Verify the full record independently from the threshold samples.
        ok &= control == (0 if limit == NARROW else 3)
        ok &= (max(frames, default=0) >= payload+28+32+28) == (limit == NORMAL)
        ok &= all(v == 3 for v in hits.values()) and result.get("tcp_bytes") == 1 << 20
        ok &= result["udp_64"] == result["udp_1392"] == 3
    assert ok, "see the three MTU records above"


def relay_mtu(mesh, inside, launch, wait, stop, pair, a, b):
    """Drop selected outer packets on ingress, before the receiver sees them.
    Start fresh processes for each bottleneck. Keep the same processes on recovery.
    """
    hosts = dict(zip("abh", (*RAW, "172.23.45.3")))
    h = mesh.enroll("h", "b", "--share-relay")
    wait(lambda: all(len(mesh.members(n)) == 3 for n in hosts))
    for proc in (a, b, h):
        stop(proc)

    def nft(n, *args):
        return cmd(*inside(n, "nft", *args))

    def count(n, chain):
        rules = json.loads(nft(n, "-j", "list", "chain", "ip", "relay_lab", chain))
        return sum(e["counter"]["packets"] for item in rules["nftables"]
                   for e in item.get("rule", {}).get("expr", []) if "counter" in e)

    for n in hosts:
        nft(n, "add", "table", "ip", "relay_lab")
        nft(n, "add", "chain", "ip", "relay_lab", "incoming",
            "{ type filter hook prerouting priority raw; policy accept; }")
        if n != "h":
            # Keep only the ordinary echo control between A and B. Block
            # direct UDP, ICE and TCP candidates, including on the return leg.
            peer = hosts["b" if n == "a" else "a"]
            match = ("iifname", "field0", "ip", "saddr", peer)
            for proto in ("tcp", "udp"):
                nft(n, "add", "rule", "ip", "relay_lab", "incoming", *match,
                    proto, "dport" if n == "b" else "sport", str(PORT), "accept")
            nft(n, "add", "rule", "ip", "relay_lab", "incoming", *match, "counter", "drop")
    for src, dst in ("ah", "ha", "bh", "hb"):
        nft(dst, "add", "chain", "ip", "relay_lab", "leg_"+src+dst)
        nft(dst, "add", "rule", "ip", "relay_lab", "incoming", "iifname", "field0",
            "ip", "saddr", hosts[src], "ip", "daddr", hosts[dst], "udp", "dport", "42421",
            "ip", "length", ">", str(NARROW), "jump", "leg_"+src+dst)

    def measure(peers):
        return json.loads(cmd(*inside("a", sys.executable, "-B", SCRIPT, "bulk", *peers)))

    def passed(result):
        return result.get("tcp_bytes") == 1 << 20 and result["udp_64"] == result["udp_1392"] == 3

    def ping():
        return sp.run(inside("a", "ping", "-n", "-c1", "-W1", "-M", "do",
                             "-s", str(df_payload("a")), pair[1]), stdout=sp.DEVNULL,
                      stderr=sp.DEVNULL, timeout=3).returncode == 0

    cases = os.environ.get("XTRIM_RELAY_EDGES", "ah,ha,bh,hb,ah+ha,bh+hb").split(",")
    for ordinal, case in enumerate(cases):
        edges = case.split("+")
        assert set(edges) <= {"ah", "ha", "bh", "hb"} and len(edges) == len(set(edges))
        emit(relay=case, state="starting", outer_ipv4_limit=NARROW)
        for edge in edges:
            nft(edge[1], "add", "rule", "ip", "relay_lab", "leg_"+edge, "counter", "drop")
        before = {n: count(n, "incoming") for n in "ab"}
        start = clock()
        h = mesh.tunnel("h", "connect", "--share-relay")
        wait(lambda: "Signed peer routes ready" in mesh.log("h"))
        b = mesh.tunnel("b", "connect")
        a = mesh.tunnel("a", "connect")
        wait(lambda: all("member relay received ciphertext" in mesh.log(n) for n in "ab"))
        wait(ping)
        ready = clock() - start
        if not ordinal:
            launch("b", "echo.log", sys.executable, "-B", SCRIPT, "serve", pair[1])
            wait(lambda: "ready" in mesh.log("echo"))
        control = measure(RAW)
        result = measure(pair)
        dropped = {e: count(e[1], "leg_"+e) for e in edges}
        direct = {n: count(n, "incoming") - before[n] for n in "ab"}
        emit(relay=case, state="limited", ready_s=round(ready, 3), large_drops=dropped,
             blocked_direct=direct, bare=control, mesh=result)
        assert passed(control) and passed(result) and all(dropped.values()) and all(direct.values()), case

        # Restore the same link. Only count complete AXIS data, not size probes.
        for e in edges:
            nft(e[1], "flush", "chain", "ip", "relay_lab", "leg_"+e)
            nft(e[1], "add", "rule", "ip", "relay_lab", "leg_"+e, "ip", "frag-off", "&", "0x3fff", "==", "0",
                "ip", "protocol", "udp", "@th,64,8", "4", "counter")
        wait(lambda: ping() and all(count(e[1], "leg_"+e) for e in edges))
        result = measure(pair)
        full = {e: count(e[1], "leg_"+e) for e in edges}
        emit(relay=case, state="restored", large_outer_data=full, mesh=result)
        assert passed(result) and all(full.values())
        for p in (a, b, h):
            assert p.poll() is None
            stop(p)
        for e in edges:
            nft(e[1], "flush", "chain", "ip", "relay_lab", "leg_"+e)


def run(binary, mode):
    assert len(cmd("ip", "-o", "link").splitlines()) == 1 and not cmd("ip", "-4", "route")
    os.umask(0o077)
    os.environ.update(AXIS_INVITE_STUN="", AXIS_HINT_MQTT="", AXIS_MESH_IPV4_ONLY="1",
                      AXIS_MESH_USER="configured", LC_ALL="C")
    cmd("mount", "--make-rprivate", "/")
    cmd("mount", "-t", "tmpfs", "tmpfs", "/run")
    for folder in ("/run/axis", "/run/netns"):
        Path(folder).mkdir()
    cmd("ip", "link", "add", "sw", "type", "bridge")
    cmd("ip", "link", "set", "sw", "up")

    def inside(n, *args):
        return "ip", "netns", "exec", n, *args

    def stop(proc):
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(5)
            except sp.TimeoutExpired:
                proc.kill()
                proc.wait()

    def launch(node, log, *args):
        with (root/log).open("w") as f:
            p = sp.Popen(inside(node, *args), stdout=f, stderr=sp.STDOUT)
        stack.callback(stop, p)
        return p

    def wait(test):
        deadline = clock()+WINDOW
        while not test():
            if clock() > deadline:
                raise TimeoutError({n: mesh.log(n)[-400:] for n in "ab" if (root/(n+".log")).exists()})
            time.sleep(.1)

    with ExitStack() as stack:
        root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        # Outer IPv4, UDP, VXLAN and the inner Ethernet header.
        overhead = 20 + 8 + 8 + 14 if mode == "--nested-mtu" else 0
        hosts = (*RAW, "172.23.45.3") if mode == "--relay-mtu" else RAW
        for n, host in zip("abh", hosts):
            cmd("ip", "netns", "add", n)
            stack.callback(cmd, "ip", "netns", "del", n)
            (root/(n+"-run")).mkdir()
            cmd("ip", "-n", n, "link", "set", "lo", "up")
            dev = "under" if overhead else "field0"
            cmd("ip", "link", "add", n+"0", "mtu", str(NORMAL+overhead), "type", "veth",
                "peer", "name", dev, "mtu", str(NORMAL+overhead), "netns", n)
            cmd("ip", "link", "set", n+"0", "master", "sw")
            cmd("ip", "link", "set", n+"0", "up")
            if overhead:
                underlay = ("172.23.46.1", "172.23.46.2")
                local, peer = underlay if n == "a" else reversed(underlay)
                cmd("ip", "-n", n, "link", "set", dev, "up")
                cmd("ip", "-n", n, "addr", "add", local+"/24", "dev", dev)
                # Keep the VXLAN transport private to VXLAN. Otherwise
                # alternate-path discovery can send Mesh directly on
                # the underlay, leaving the measured interface idle.
                cmd(*inside(n, "nft", "add", "table", "ip", "vxlan_lab"))
                cmd(*inside(n, "nft", "add", "chain", "ip", "vxlan_lab", "out",
                            "{ type filter hook output priority filter; policy accept; }"))
                cmd(*inside(n, "nft", "add", "rule", "ip", "vxlan_lab", "out",
                            "oifname", dev, "udp", "dport", "4789", "accept"))
                cmd(*inside(n, "nft", "add", "rule", "ip", "vxlan_lab", "out",
                            "oifname", dev, "drop"))
                cmd("ip", "-n", n, "link", "add", "field0", "mtu", str(NORMAL),
                    "type", "vxlan", "id", "49", "local", local, "remote", peer,
                    "dstport", "4789", "dev", dev)
            cmd("ip", "-n", n, "link", "set", "field0", "up")
            cmd("ip", "-n", n, "addr", "add", host+"/24", "dev", "field0")
            if overhead:
                cmd("ip", "-n", n, "route", "add", "default", "dev", "field0", "src", host)
        mesh = Managed(binary, root, inside, launch, wait)
        mesh.run("b", "create", root/"net", data="fixture\n")
        b = mesh.tunnel("b", "connect")
        wait(lambda: "Signed peer routes ready" in mesh.log("b"))
        a = mesh.enroll("a", "b")
        pair = tuple(mesh.address(n) for n in "ab")
        wait(lambda: sp.run(inside("a", "ping", "-n", "-c1", "-W1", pair[1]),
                            stdout=sp.DEVNULL, stderr=sp.DEVNULL, timeout=3).returncode == 0)
        if mode == "--relay-mtu":
            relay_mtu(mesh, inside, launch, wait, stop, pair, a, b)
            return
        launch("b", "echo.log", sys.executable, "-B", SCRIPT, "serve", pair[1])
        wait(lambda: "ready" in mesh.log("echo"))
        if mode in ("--mtu", "--nested-mtu"):
            launch("b", "frames.log", sys.executable, "-B", SCRIPT, "observe")
            wait(lambda: "ready" in mesh.log("frames"))
            size_test(inside, mesh, pair, overhead)
            # Retain the original full set of DF probes, including 1392,
            # with the interface size used before XL2. Only the sending
            # fixture changes. The receiving endpoint keeps its default.
            if df_payload("a") < SIZES[-1]:
                cmd("ip", "-n", "a", "link", "set", "axis0", "mtu", str(SIZES[-1]+28))
                assert df_payload("a") == SIZES[-1]
                size_test(inside, mesh, pair, overhead)
        else:
            sp.run(inside("a", sys.executable, "-B", SCRIPT, "recover", *pair, mode),
                   check=True, timeout=OUTAGE+2*WINDOW+10)
        assert a.poll() is None and b.poll() is None


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("assertions are required")
    if os.geteuid() or any(os.readlink(f"/proc/self/ns/{ns}") == os.readlink(f"/proc/1/ns/{ns}")
                           for ns in ("net", "mnt")):
        raise SystemExit("run as root inside unshare -m -n")
    task = sys.argv[1] if len(sys.argv) > 1 else ""
    if task == "serve":
        serve(sys.argv[2])
    elif task == "observe":
        observe()
    elif task == "bulk":
        bulk(tuple(sys.argv[2:4]))
    elif task == "recover":
        recovery(tuple(sys.argv[2:4]), sys.argv[4] == "--recovery")
    elif len(sys.argv) == 3 and sys.argv[2] in ("--mtu", "--recovery", "--passive", "--relay-mtu", "--nested-mtu"):
        run(Path(task).resolve(strict=True), sys.argv[2])
    else:
        raise SystemExit(__doc__)
