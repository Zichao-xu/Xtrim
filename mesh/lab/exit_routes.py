"""Signed exit in isolated namespaces. Substitute only the host resolver setter."""
import sys
import time


def exercise(binary, root, devices, ips, ns, cmd, launch, stop, ping):
    net = root / "group"
    for n in "ab":
        (root / (n + ".card")).write_text(cmd(binary, "--home", root / n, "init", ips[n]))
    table = root / "map"
    table.write_text(f"{ips['a']} exit 192.0.2.1 exit\n{ips['b']} client - peer\n")
    cmd(binary, "--home", root / "admin", "sign", net, "--map", table, root / "a.card", root / "b.card")
    resolver = root / "resolvectl"
    resolver.write_text('#!/bin/sh\necho "$@" >> "$0.log"\n')
    resolver.chmod(0o700)

    def start(n, log, *args):
        return launch(n, log, "unshare", "--mount", "--propagation", "private",
                      "sh", "-ec", 'mount --bind "$1" /run/axis; PATH="$2:$PATH"; shift 2; exec "$@"',
                      "test", root / (n + "-run"), root, binary, "--home", root / n,
                      "connect", net, *args)

    def wait(log, message):
        for _ in range(200):
            if message in (root / log).read_text():
                return
            time.sleep(.05)
        raise AssertionError((root / log).read_text())

    start("a", "exit.log")
    wait("exit.log", "Signed peer routes ready")
    client = start("b", "reject.log", "--exit-node", ips["a"])
    assert client.wait(timeout=12) != 0
    wait("reject.log", "exit DNS unavailable")
    assert not (root / "resolvectl.log").exists()
    # Answer the client's root NS probe on the exit's signed address.
    launch("a", "dns.log", sys.executable, "-c", """
import socket, sys
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind((sys.argv[1], 53))
q, src = s.recvfrom(512)
s.sendto(q[:2] + b'\\x83\\x80' + q[4:], src)
""", ips["a"])
    client = start("b", "client.log", "--exit-node", ips["a"])
    wait("client.log", "Routing IPv4")
    route = ("ip", "-n", ns["b"], "route", "show")
    for prefix in ("0.0.0.0/1", "128.0.0.0/1"):
        assert prefix in cmd(*route)
    assert not ping("b", "b", "a")
    stop(client)
    assert not any(line.split()[0].endswith("/1") for line in cmd(*route).splitlines())
    lines = (root / "resolvectl.log").read_text().splitlines()
    assert lines == ["status", f"dns axis0 {ips['a']}", "domain axis0 ~.", "revert axis0"], lines
    print("Signed exit, DNS rejection, traffic and cleanup passed")
