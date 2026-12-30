# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""B keeps its selected exit R after R acquires a different public IP.

Both ends use two isolated STUN observers. LAB_READDRESS_CONFLICT selects
which sees a disagreement (both, gateway, member, none). LAB_READDRESS_MEMBER
can select a different client binary for B, including during enrollment.
"""
import os
import subprocess as sp
import sys
import time
from pathlib import Path

ATTEMPT = 25  # seconds a client waits before it gives the previous exit back


def exercise(app, root, inside, launch, stop, wait, ip, nft):
    from exit_routes import resolver_tools, start_exit_dns
    from managed import Managed

    conflict = os.environ.get("LAB_READDRESS_CONFLICT", "both")
    if conflict not in ("both", "gateway", "member", "none"):
        raise ValueError("LAB_READDRESS_CONFLICT must be both, gateway, member or none")
    member = Path(os.environ.get("LAB_READDRESS_MEMBER", app)).resolve(strict=True)
    mode = os.environ.get("LAB_READDRESS_MODE", "restart")
    if mode not in ("restart", "live", "relay"):
        raise ValueError("LAB_READDRESS_MODE must be restart, live or relay")
    print(f"Readdress: gateway={app} member={member} conflict={conflict} mode={mode}", flush=True)
    mesh = Managed(app, root, inside, launch, wait)
    client = Managed(member, root, inside, launch, wait)
    lab = Path(__file__).resolve().parent
    os.environ["AXIS_INVITE_STUN"] = os.environ["AXIS_HINT_MQTT"] = ""
    for proto, dport in (("udp", "42420-42421"), ("tcp", "42420")):
        nft("r", "add", "rule", "ip", "nat", "input", proto, "dport", dport, "accept")
    nft("r", "add", "rule", "ip", "nat", "input", "iifname", "axis0", "accept")
    nft("r", "add", "rule", "ip", "nat", "input", "ct", "state", "established,related", "accept")

    # H sees S's address when B goes direct and R's address only through the exit.
    outside = "203.0.113.1"
    if mode != "relay":
        ip("h", "addr", "add", outside + "/32", "dev", "lo")
    launch("h", "outside.log", sys.executable, "-c", """
import socket, sys
with socket.socket() as server:
    server.bind((sys.argv[1], 0))
    server.listen()
    print(server.getsockname()[1], flush=True)
    while True:
        conn, src = server.accept()
        with conn:
            conn.sendall(socket.inet_aton(src[0]))
""", outside)
    wait(lambda: mesh.log("outside").strip().isdigit())
    port = mesh.log("outside").strip()
    nft("r", "add", "rule", "ip", "nat", "forward", "iifname", "axis0", "oifname", "rh",
        "ip", "daddr", outside, "tcp", "dport", port, "accept")
    start_exit_dns(launch, "r")
    wait(lambda: "ready" in mesh.log("dns"))
    dns = root/"b.dns"
    os.environ["AXIS_TEST_DNS"] = str(dns)
    os.environ["PATH"] = str(resolver_tools(root)) + os.pathsep + os.environ["PATH"]

    mesh.run("r", "create", root/"net", data="fixture\n")
    gateway = mesh.address("r")
    mesh.run("r", "set-exit", gateway, "192.0.2.2", data="fixture\n")
    r = mesh.tunnel("r", "connect")
    wait(lambda: "Signed peer routes ready" in mesh.log("r"))
    if mode == "relay":
        # A third, already enrolled member volunteers its existing tunnel.
        # It must not become the egress for B's ordinary Internet connections.
        mesh.enroll("c", "r", "--share-relay")
    server, ticket = mesh.invite("r", "b")
    b = client.tunnel("b", "connect", ticket=ticket)
    wait(lambda: "Signed peer routes ready" in mesh.log("b"))
    assert server.wait(timeout=6) == 0 and b.poll() is None

    def ping():
        return sp.run(inside("b", "ping", "-c1", "-W1", gateway), timeout=3,
                      stdout=sp.DEVNULL, stderr=sp.DEVNULL).returncode == 0

    def check_source(expected, check_dns=False):
        # A fresh connection and DNS transaction each time. No host resolver access.
        actual = sp.check_output(inside("b", sys.executable, "-c", r"""
import os, socket, sys
with socket.create_connection((sys.argv[1], int(sys.argv[2])), timeout=3) as s:
    print(socket.inet_ntoa(s.recv(4, socket.MSG_WAITALL)))
if sys.argv[3]:
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.settimeout(3)
        s.connect((sys.argv[3], 53))
        q = os.urandom(2) + b"\x01\x00\x00\x01" + bytes(7) + b"\x00\x02\x00\x01"
        s.send(q)
        answer = s.recv(512)
        assert answer[:8] == q[:2] + b"\x81\x80\x00\x01\x00\x01" and answer[12:17] == q[12:]
""", outside, port, gateway if check_dns else ""), text=True, timeout=10).strip()
        assert actual == expected, (actual, expected)

    def confirm_exit(expected, started):
        wait(lambda: ping() and "Routing IPv4 and system DNS via " + gateway in mesh.log("b"), ATTEMPT)
        assert gateway in dns.read_text()
        check_source(expected, check_dns=True)
        elapsed = time.monotonic() - started
        assert elapsed <= ATTEMPT, f"Exit TCP and DNS took {elapsed:.2f} seconds"
        print(f"Member reached original exit in {elapsed:.1f} s; DNS answered, TCP source {expected}", flush=True)

    def use_exit(expected):
        dns.unlink(missing_ok=True)
        started = time.monotonic()
        proc = client.tunnel("b", "connect")
        confirm_exit(expected, started)
        return proc

    wait(ping)
    check_source("198.51.100.2")
    stop(b)
    client.run("b", "exit", gateway)
    if mode != "live":
        stop(use_exit("192.0.2.2"))
    stop(r)

    def move(node, net):
        ip(node, "addr", "add", net+".9/24", "dev", node+"h")
        ip(node, "addr", "del", net+".2/24", "dev", node+"h")
        ip(node, "addr", "replace", net+".9/24", "dev", node+"h")
        ip(node, "route", "replace", "default", "via", net+".1")

    if mode != "live":
        move("r", "192.0.2")
    if mode == "relay":
        # Leave only R-C and B-C. Traffic to the observation servers on H
        # is local to H, so these rules cannot make discovery fail by design.
        nft("h", "add", "table", "ip", "relay_only")
        nft("h", "add", "chain", "ip", "relay_only", "transit",
            "{ type filter hook forward priority filter; }")
        for src, dst in (("hr", "hs"), ("hs", "hr")):
            nft("h", "add", "rule", "ip", "relay_only", "transit", "iifname", src,
                "oifname", dst, "counter", "drop")
    launch("h", "direct.log", sys.executable, lab/"observer.py", "192.0.2.1", "3478")
    launch("h", "proxied.log", sys.executable, lab/"observer.py", "192.0.2.1", "3479", "different")
    launch("h", "second.log", sys.executable, lab/"observer.py", "192.0.2.1", "3480")
    launch("h", "broker.log", sys.executable, lab/"hint_broker.py", "192.0.2.1")
    wait(lambda: "ready" in mesh.log("broker"))
    os.environ["AXIS_HINT_MQTT"] = "192.0.2.1:1883"

    def observers(side):
        different = conflict in ("both", side)
        other = 3479 if different else 3480
        os.environ["AXIS_INVITE_STUN"] = f"192.0.2.1:3478,192.0.2.1:{other}"
        return different

    r_report = observers("gateway")
    r = mesh.tunnel("r", "connect")
    wait(lambda: "Signed peer routes ready" in mesh.log("r"))
    b_report = observers("member")
    phase = float(os.environ.get("LAB_READDRESS_PHASE", "31"))
    offset = {"r": 0, "b": 0}
    if mode == "live":
        b = use_exit("192.0.2.2")
        time.sleep(phase)  # allow the initial exchange to end
        before = dns.read_bytes()
        offset = {n: len(mesh.log(n)) for n in "rb"}
        started = time.monotonic()
        move("s", "198.51.100")  # B cannot see this upstream address change
        move("r", "192.0.2")
        confirm_exit("192.0.2.9", started)
        assert dns.read_bytes() == before and r.poll() is None and b.poll() is None
    else:
        time.sleep(phase)  # start B after the initial exchange window
        use_exit("192.0.2.9")
        if mode == "relay":
            assert "member relay received ciphertext" in mesh.log("b")
    def seen(node, different):
        # The old path or volunteer may supply an optional third observation.
        # Require both configured fixtures to see the new tuple independently.
        host = "192.0.2.9" if node == "r" else ("198.51.100.9" if mode == "live" else "198.51.100.2")
        def observed_ports(name, changed):
            ports = set()
            for line in mesh.log(name).splitlines():
                fields = line.split()
                if len(fields) != 3 or fields[0] != host:
                    continue
                src, reported = map(int, fields[1:])
                if reported == src ^ int(changed):
                    ports.add(src)
            return ports
        primary = observed_ports("direct", False)
        other = observed_ports("proxied" if different else "second", different)
        if not primary.intersection(other):
            return None
        log = mesh.log(node)[offset[node]:]
        counts = ((2, 0), (2, 1), (3, 0)) if mode != "restart" else ((2, 0),)
        for n, missing in counts:
            report = f"STUN {n} responses, {missing} missing, {2 if different else 1} distinct mappings"
            if report in log:
                return report
        return None
    wait(lambda: seen("r", r_report) and seen("b", b_report))
    print(f"R: {seen('r', r_report)}; B: {seen('b', b_report)}", flush=True)
