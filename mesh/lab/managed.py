"""No default route or outside service. Only the invitation crosses namespaces."""
import json
import subprocess as sp
import time
import sys
from pathlib import Path


def exercise(binary, root, devices, ips, ns, cmd, launch, stop, ping):
    def run(n, *args, data=None, ok=True):
        p = sp.run(["ip", "netns", "exec", ns[n], binary, "--home", root/n, *args],
                   input=data, capture_output=True, text=True, timeout=40 if args[0] == "invite-offline" else 15)
        assert (p.returncode == 0) == ok, p.stderr
        return p.stdout

    def wait(test):
        end = time.monotonic() + 20
        while not test():
            if time.monotonic() > end:
                raise AssertionError([p.read_text()[-500:] for p in root.glob("*.log")])
            time.sleep(.1)

    def tunnel(n, *args):
        return launch(n, n+".log", "unshare", "--mount", "--propagation", "private",
                      "sh", "-ec", 'mount --bind "$1" /run/axis; shift; exec "$@"',
                      "mesh", root/(n+"-run"), binary, "--home", root/n, *args)

    def members(n):
        return json.loads(run(n, "peers", "--json"))["members"]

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
        token = root / (issuer+n+".ticket")
        server = launch(issuer, "invite-"+n+".log", "sh", "-ec",
                        'echo fixture | "$1" --home "$2" invite 20 > "$3"',
                        "mesh", binary, root/issuer, token)
        wait(lambda: token.exists() and token.stat().st_size > 0)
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
        proc = launch(
            n, n+".log", "unshare", "--mount", "--propagation", "private", "sh", "-ec",
            'mount --bind "$1" /run/axis; "$2" --home "$3" accept < "$4"; exec "$2" --home "$3" connect',
            "mesh", root/(n+"-run"), binary, root/n, token)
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
            return launch("c", "c.log", "unshare", "--mount", "--propagation", "private",
                          "sh", "-ec", 'mount --bind "$1" /run/axis; "$2" --home "$3" accept < "$4"; exec "$2" --home "$3" connect',
                          "mesh", root/"c-run", binary, root/"c", invite)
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
        wait(lambda: selected("IPv4"))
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
