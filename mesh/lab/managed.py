# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Format 7 admission, live state and isolated managed network checks."""
import json
import subprocess as sp
import time
import sys
from pathlib import Path


class Managed:
    def __init__(self, app, root, inside, launch, wait):
        self.app, self.root = app, root
        self.inside, self.launch, self.wait = inside, launch, wait

    def run(self, n, *args, data=None, home=None, ok=True):
        p = sp.run(self.inside(n, self.app, "mesh", "--home", self.root/(home or n), *args),
                   input=data, capture_output=True, text=True, timeout=40 if args[0] == "invite-offline" else 15)
        assert (p.returncode == 0) == ok, p.stderr
        return p.stdout if ok or args[0] == "invite" else p.stderr

    def invite(self, n, name, home=None):
        ticket = self.root/(name+".ticket")
        ticket.unlink(missing_ok=True)
        server = self.launch(n, name+"-invite.log", "sh", "-ec",
                        'echo fixture > "$3.in"; exec "$1" mesh --home "$2" invite 45 < "$3.in" > "$3"',
                        "mesh", self.app, self.root/(home or n), ticket)
        self.wait(lambda: ticket.exists() and ticket.stat().st_size)
        return server, ticket

    def tunnel(self, n, *args, ticket="/dev/null"):
        # axis join runs accept, then starts connect as a service. Keep both
        # steps in the namespace without installing a system service.
        return self.launch(n, n+".log", "unshare", "--mount", "--propagation", "private",
                           "sh", "-ec", 'mount --bind "$1" /run/axis; shift; '
                           'if [ "$0" != /dev/null ]; then "$1" mesh --home "$4" accept < "$0"; fi; exec "$@"',
                           ticket, self.root/(n+"-run"), self.app, "mesh", "--home", self.root/n, *args)

    def enroll(self, n, issuer, *options):
        server, ticket = self.invite(issuer, n)
        proc = self.tunnel(n, "connect", *options, ticket=ticket)
        self.wait(lambda: "Signed peer routes ready" in self.log(n))
        assert server.wait(timeout=6) == 0 and proc.poll() is None
        return proc

    def log(self, n):
        return (self.root/(n+".log")).read_text()

    def handshakes(self, n):
        """Read live engine state by signed tunnel address."""
        import socket

        with socket.socket(socket.AF_UNIX) as sock:
            sock.settimeout(2)
            sock.connect(str(self.root/(n+"-run")/"axis0.sock"))
            sock.sendall(b"get=1\n\n")
            data = bytearray()
            while not data.endswith(b"\n\n"):
                chunk = sock.recv(4096)
                assert chunk
                data.extend(chunk)
        assert data.endswith(b"errno=0\n\n")
        result = {}
        for block in data.decode().split("\npublic_key=")[1:]:
            entries = [line.split("=", 1) for line in block.splitlines()[1:] if line]
            fields = dict(entries)
            stamp = int(fields["last_handshake_time_sec"]), int(fields["last_handshake_time_nsec"])
            if stamp[0]:
                # A signed subnet and exit routes repeat allowed_ip. They
                # are not the member's own /32 and must not replace it.
                owners = [v[:-3] for k,v in entries if k == "allowed_ip" and v.endswith("/32")]
                if len(owners) > 1:  # also allow a signed single-host subnet
                    members = {row["ip"] for row in self.members(n)}
                    owners = [ip for ip in owners if ip in members]
                assert len(owners) == 1, owners
                result[owners[0]] = stamp
        return result

    def members(self, n):
        roster = json.loads(self.run(n, "peers", "--json"))
        assert roster["format"] == 7
        return roster["members"]

    def address(self, n):
        return next(row["ip"] for row in self.members(n) if row["self"])


def exercise(binary, root, devices, ips, ns, cmd, launch, stop, ping):
    def wait(test):
        end = time.monotonic() + 20
        while not test():
            if time.monotonic() > end:
                raise AssertionError([p.read_text()[-500:] for p in root.glob("*.log")])
            time.sleep(.1)

    def inside(n, *args):
        return ("ip", "netns", "exec", ns[n], *args)

    mesh = Managed(binary, root, inside, launch, wait)
    run, tunnel, members = mesh.run, mesh.tunnel, mesh.members

    # Test-only restrictions inside the isolated guest. UDP admission for B,
    # TCP fallback for C. Do not touch the tunnel's own membership socket.
    def nft(n, *args):
        return cmd("ip", "netns", "exec", ns[n], "nft", *args)

    v6 = sys.argv[2:] == ["--managed-v6"]
    family, address = ("ip6", "2001:db8::1") if v6 else ("ip", "192.0.2.1")
    if v6:
        for i, n in enumerate("ab", 1):
            cmd("ip", "-n", ns[n], "-6", "addr", "add", f"2001:db8::{i}/64",
                "dev", devices[n], "nodad")
    for n, protocol in (("b", "tcp"), ("c", "udp")):
        nft(n, "add", "table", "inet", "admission")
        nft(n, "add", "chain", "inet", "admission", "out",
            "{ type filter hook output priority filter; policy accept; }")
        nft(n, "add", "rule", "inet", "admission", "out", "ip", "daddr", "192.0.2.1",
            protocol, "dport", "42420", "counter", "drop")
    if v6:
        nft("b", "add", "rule", "inet", "admission", "out", "ip6", "daddr",
            address, "tcp", "dport", "42420", "counter", "drop")
        nft("b", "add", "rule", "inet", "admission", "out", "ip", "daddr",
            "192.0.2.1", "udp", "dport", "42420", "counter", "drop")
    nft("b", "add", "chain", "inet", "admission", "inbound",
        "{ type filter hook input priority filter; policy accept; }")
    nft("b", "add", "rule", "inet", "admission", "inbound", family, "saddr",
        address, "udp", "sport", "42420", "numgen", "inc", "mod", "41",
        "==", "40", "counter", "drop")

    processes = {}
    def admit(n, issuer="a"):
        server, token = mesh.invite(issuer, issuer+n)
        if n == "b":
            cmd("ip", "netns", "exec", ns[n], sys.executable, "-c", r"""
import hmac, socket, sys
from pathlib import Path
key = bytes.fromhex(Path(sys.argv[1]).read_text())[44:76]
def mac(data):
    return hmac.digest(key, b'AXIS invitation datagram v1\0' + data, 'sha3_256')
with socket.socket(socket.AF_INET6 if ':' in sys.argv[2] else socket.AF_INET, socket.SOCK_DGRAM) as s:
    s.connect((sys.argv[2], 42420))
    s.settimeout(.4)
    body = b'H' + bytes(66)
    honest = mac(body) + body
    for bad in (bytes(32)+body, honest[:-1], honest+b'x'):
        s.send(bad)
        try:
            s.recv(1232)
        except socket.timeout:
            continue
        raise AssertionError("invalid datagram received a response")
    s.send(honest)
    answer = s.recv(1232)
    assert len(answer) == len(honest) and answer[32:33] == b'C' and answer[:32] == mac(answer[32:])
""", token, address)
        proc = tunnel(n, "connect", ticket=token)
        wait(lambda: "Signed peer routes ready" in (root/(n+".log")).read_text())
        assert proc.poll() is None and server.wait(timeout=5) == 0
        result = (root/(n+".log")).read_text()
        assert ("Invitation delivered over UDP" in result) == (n == "b" or issuer == "b")
        if n == "b":
            assert ("over UDP IPv6" if v6 else "over UDP IPv4") in result
        elif issuer == "a":
            assert "Invitation delivered over TCP" in result
        counts = nft(n, "list", "table", "inet", "admission")
        assert "counter packets 0 " not in counts, counts
        print("Admission", issuer, n, result.split("Invitation delivered over ")[1].splitlines()[0], flush=True)
        ips[n] = next(i["ip"] for i in members(n) if i["self"])
        wait(lambda: not ping(n, n, issuer))
        processes[n] = proc
        return token.read_text().splitlines()[0]+"\n"

    run("a", "create", root/"net", data="fixture\n")
    run("a", "invite", "1", data="wrong\n", ok=False)
    expired = run("a", "invite", "2", data="fixture\n", ok=False)
    assert expired.startswith("41584936")
    run("b", "accept", data=expired, ok=False)
    assert not (root/"b/network").exists()
    ips["a"] = members("a")[0]["ip"]
    a = tunnel("a", "connect", "--share-relay")
    wait(lambda: "Signed peer routes ready" in (root/"a.log").read_text())
    ticket = admit("b")
    run("c", "accept", data=ticket, ok=False)
    if sys.argv[2:] == ["--managed-offline"]:
        stop(processes["b"])
        delegate = tunnel("b", "connect", "--redeem")
        wait(lambda: (root/"a/redeemer").exists())
        issued = run("a", "invite-offline", "90", data="fixture\n")
        assert issued.startswith("41584939") and len(issued.splitlines()) == 1
        stop(a)
        stop(delegate)
        delegate = tunnel("b", "connect", "--redeem")
        wait(lambda: (root/"b/ready").exists())
        def accept_once():
            invite = root/"offline.ticket"
            invite.write_text(issued)
            return tunnel("c", "connect", ticket=invite)
        wrong = bytearray.fromhex(issued)
        wrong[-1] ^= 1  # valid bootstrap key, wrong invitation signing key
        run("c", "accept", data=wrong.hex()+"\n", ok=False)
        assert not (root/"c/network").exists() and not list((root/"b").glob("spent-*"))
        c = accept_once()
        wait(lambda: "Signed peer routes ready" in (root/"c.log").read_text())
        assert len(members("c")) == len(members("b")) == 3
        ips["c"] = next(row["ip"] for row in members("c") if row["self"])
        wait(lambda: not ping("c", "c", "b") and not ping("b", "b", "c"))
        stop(c)
        stop(delegate)
        roster = root/"c/network"
        original = roster.read_bytes()
        for offset in (8, 31, -1, -2421, -2600):
            forged = bytearray(original)
            forged[offset] ^= 1
            roster.write_bytes(forged)
            run("c", "peers", "--json", ok=False)
        roster.write_bytes(original)
        (root/"c").rename(root/"joined")
        delegate = tunnel("b", "connect", "--redeem")
        wait(lambda: "Signed peer routes ready" in (root/"b.log").read_text())
        replay = accept_once()
        assert replay.wait(timeout=12) != 0 and not (root/"c/network").exists()
        assert len(members("b")) == 3
        (root/"c").rename(root/"rejected")
        (root/"joined").rename(root/"c")
        c = tunnel("c", "connect")
        wait(lambda: not ping("b", "b", "c"))
        a = tunnel("a", "connect")
        wait(lambda: len(members("a")) == 3 and
             len({(root/n/"network").read_bytes() for n in "abc"}) == 1)
        # The administrator's first edit after a delegated admission is its checkpoint (E055 M1).
        for n in "cab":
            for op, value in (("set-subnet", "192.168.77.0/24"), ("set-exit", "192.0.2.1")):
                run("a", op, ips[n], value, data="fixture\n")
                run("a", op, ips[n], "off", data="fixture\n")
        run("a", "revoke", ips["c"], data="fixture\n")
        wait(lambda: len(members("b")) == 2)
        wait(lambda: not ping("a", "a", "b"))
        assert ping("c", "c", "b")
        print("Offline redemption, wrong seed, restart, traffic, tamper, replay, reconciliation and withdrawal passed")
        return
    traffic = Path(__file__).with_name("traffic.py")
    def flowing(src, dst, name):
        log = root / (name + ".log")
        launch(dst, name+"-server.log", sys.executable, traffic, "server", ips[src], ips[dst])
        wait(lambda: "ready" in (root/(name+"-server.log")).read_text())
        proc = launch(src, log.name, sys.executable, traffic, "client", ips[src], ips[dst])
        def check():
            before = log.stat().st_size
            wait(lambda: log.stat().st_size > before)
            assert proc.poll() is None
        check()
        return check
    original = flowing("b", "a", "original")
    if v6:
        def selected(family):
            for src, dst in (("a", "b"), ("b", "a")):
                paths = [line for line in (root/(src+".log")).read_text().splitlines()
                         if line.startswith(ips[dst]+" IPv") and line.endswith(" direct")]
                if not paths or family not in paths[-1]:
                    return False
            return True

        wait(lambda: selected("IPv4"))
        for n, addr in (("a", "192.0.2.2"), ("b", "192.0.2.1")):
            cmd("ip", "-n", ns[n], "route", "add", "blackhole", addr+"/32")
        wait(lambda: selected("IPv6"))
        original()
        for n, addr in (("a", "192.0.2.2"), ("b", "192.0.2.1")):
            cmd("ip", "-n", ns[n], "route", "del", "blackhole", addr+"/32")
        # Restoring an equally good route should not force a switch.
        # Exercise the reverse failure on the same uninterrupted stream.
        original()
        for n, addr in (("a", "2001:db8::2"), ("b", "2001:db8::1")):
            cmd("ip", "-n", ns[n], "-6", "route", "add", "blackhole", addr+"/128")
        wait(lambda: selected("IPv4"))
        original()
        for n, addr in (("a", "2001:db8::2"), ("b", "2001:db8::1")):
            cmd("ip", "-n", ns[n], "-6", "route", "del", "blackhole", addr+"/128")
        original()
        print("Live TCP survived IPv4 to IPv6 and back", flush=True)
    admit("c")
    wait(lambda: len(members("b")) == 3)
    wait(lambda: not ping("b", "b", "c"))
    original()
    live = flowing("b", "c", "transition")
    print("Three members joined and synced", flush=True)
    wait(lambda: all("Member seed connected" in (root/(n+".log")).read_text() for n in "bc"))
    # Drop the outer direct path only in the isolated lab.
    for n, dst in (("b", "192.0.2.3"), ("c", "192.0.2.2")):
        cmd("ip", "-n", ns[n], "route", "add", "blackhole", dst+"/32")
    time.sleep(2)
    wait(lambda: not ping("b", "b", "c"))
    wait(lambda: "member relay received ciphertext" in (root/"b.log").read_text())
    live()
    for n, dst in (("b", "192.0.2.3"), ("c", "192.0.2.2")):
        cmd("ip", "-n", ns[n], "route", "del", "blackhole", dst+"/32")
    wait(lambda: all((root/(n+".log")).read_text().count(ips[other]+" IPv4") >= 2
                     for n, other in (("b", "c"), ("c", "b"))))
    live()
    stop(a)
    wait(lambda: not ping("b", "b", "c"))
    live()
    print("TCP survived relay, direct recovery and creator shutdown", flush=True)
    # Move only the locked admin backup. B keeps its own identity.
    run("b", "recover", root/"a/admin.vault", data="wrong\n", ok=False)
    run("b", "recover", root/"a/admin.vault", data="fixture\n")
    live()
    run("b", "revoke", ips["c"], data="fixture\n")
    assert len(members("b")) == 2
    wait(lambda: ping("c", "c", "b"))
    assert ping("c", "c", "b")
    stop(processes["c"])
    (root/"c").rename(root/"withdrawn")
    admit("c", "b")
    assert len(members("b")) == len(members("c")) == 3
    print("Online recovery, withdrawal and fresh enrollment without A", flush=True)


def udp_overflows(net):
    """Namespace totals survive socket replacement during roster changes."""
    rows = (net/"snmp").read_text().splitlines()
    fields, values = [row.split() for row in rows if row.startswith("Udp:")]
    total = int(values[fields.index("RcvbufErrors")])
    if (net/"snmp6").exists():
        rows = (net/"snmp6").read_text().splitlines()
        total += int(dict(row.split() for row in rows)["Udp6RcvbufErrors"])
    return total


def scale_test(binary, root, ns, inside, launch, ping):
    from concurrent.futures import ThreadPoolExecutor
    from itertools import permutations
    import os

    def wait(test, timeout=45):
        end = time.monotonic() + timeout
        while not test():
            assert all(p.poll() is None for p in procs.values()), "member exited"
            if time.monotonic() > end:
                raise TimeoutError("scale checkpoint")
            time.sleep(.1)

    def memory(proc):
        base = Path("/proc")
        pid = str(proc.pid)
        children = (base/pid/"task"/pid/"children").read_text().split()
        assert len(children) == 1, children
        total = 0
        for child in (pid, *children):
            rows = (base/child/"smaps_rollup").read_text().splitlines()
            total += int(next(row.split()[1] for row in rows if row.startswith("Rss:")))
        return total

    mesh = Managed(binary, root, inside, launch, wait)
    started = time.monotonic()
    mesh.run("a", "create", root/"net", data="fixture\n")
    procs = {"a": mesh.tunnel("a", "connect")}
    wait(lambda: "Signed peer routes ready" in mesh.log("a"))
    for n in list(ns)[1:]:
        procs[n] = mesh.enroll(n, "a")
        if len(procs) % 10 == 0 or len(procs) == len(ns):
            print(len(procs), "admitted in", round(time.monotonic()-started, 2), "s", flush=True)
    ips = {n: mesh.address(n) for n in ns}
    expected = set(ips.values())
    assert len(expected) == len(ns)
    roster = (root/"a/network").read_bytes()

    def ready(n):
        return ((root/n/"network").read_bytes() == roster and
                mesh.handshakes(n).keys() == expected - {ips[n]})

    # Allow one E047 key lifetime for the last signed update to converge.
    wait(lambda: all(ready(n) for n in ns), 180)
    elapsed = time.monotonic()-started
    print("Engine starts:", sum("userspace data path" in mesh.log(n) for n in ns), "userspace,",
          sum("kernel data path" in mesh.log(n) for n in ns), "kernel")
    print(len(ns), "members synced and paired in", round(elapsed, 2), "s", flush=True)

    def probe(pair):
        src, dst = pair
        try:
            return ping(src, src, dst, ips) == 0
        except sp.TimeoutExpired:
            return False

    pairs = list(permutations(ns, 2))
    failed = pairs
    nets = [Path("/proc") / str(p.pid) / "net" for p in procs.values()]
    before = [udp_overflows(net) for net in nets]
    # Preserve the former scale lab's three attempts per direction. Keep
    # first-pass loss visible and never count retries as new directions.
    with ThreadPoolExecutor(max_workers=len(os.sched_getaffinity(0))) as pool:
        for attempt in range(1, 4):
            failed = [pair for pair, ok in zip(failed, pool.map(probe, failed)) if not ok]
            print("Attempt", attempt, "unanswered:", len(failed), failed, flush=True)
            if not failed:
                break
    after = [udp_overflows(net) for net in nets]
    for phase, counts in (("setup", before), ("probes", [b - a for a, b in zip(before, after)])):
        affected = {i: n for i, n in enumerate(counts, 1) if n}
        print("UDP receive overflows during", phase, sum(counts), "across", len(affected), "members", affected)
    print("Directed pings:", len(pairs), "total,", len(pairs)-len(failed), "passed,", len(failed), "failed")
    rss = [memory(proc) for proc in procs.values()]
    print("RSS KiB in admission order:", *rss)
    print("Mesh + engine RSS KiB/member: mean %.1f min %d max %d" % (sum(rss)/len(rss), min(rss), max(rss)))
    assert not failed, failed
    assert not any(after), "UDP receive queue overflow"
