# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Format 7 exit and gateway subnet: signed roles, the desktop's choice, traffic and withdrawal.

A creates the network and is the gateway: an "internet" host W behind it (NAT) and a LAN host L
on its signed subnet. B reaches A only through its default route, chooses A as its exit and must
keep its outer Mesh path on the uplink after the exit's default routes appear. C uses the subnet
without an exit. No physical uplink or outside service.
"""
import json
import os
import subprocess as sp
import sys
import time
from pathlib import Path


def resolver_tools(root):
    # Fake resolvectl and resolvconf record the exit DNS change instead of editing the guest's resolver.
    tools = root/"tools"
    tools.mkdir()
    for tool, body in (("resolvectl", 'echo "$@" >> "$AXIS_TEST_DNS"'),
                       ("resolvconf", 'echo "$@" >> "$AXIS_TEST_DNS"; cat >> "$AXIS_TEST_DNS"')):
        (tools/tool).write_text("#!/bin/sh\n" + body + "\n")
        (tools/tool).chmod(0o755)
    return tools


def start_exit_dns(launch, node):
    launch(node, "dns.log", sys.executable, "-c", r"""
import socket
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 53))
print("ready", flush=True)
while True:
    q, src = s.recvfrom(512)
    if len(q) >= 17:
        s.sendto(q[:2] + b"\x81\x80" + q[4:6] + b"\x00\x01\x00\x00\x00\x00" + q[12:17] +
                 b"\xc0\x0c\x00\x02\x00\x01\x00\x00\x00\x3c\x00\x01\x00", src)
""")


def exercise(binary, root, devices, ips, ns, cmd, launch, stop, ping):
    def run(n, *args, data=None, ok=True):
        p = sp.run(["ip", "netns", "exec", ns[n], binary, "mesh", "--home", root/n, *args],
                   input=data, capture_output=True, text=True, timeout=15)
        assert (p.returncode == 0) == ok, (args, p.stdout, p.stderr)
        return p.stdout if ok else p.stderr

    def log(n):
        return (root/(n+".log")).read_text()

    def wait(test, timeout=25):
        end = time.monotonic() + timeout
        while not test():
            if time.monotonic() > end:
                raise AssertionError({p.name: p.read_text()[-900:] for p in root.glob("*.log")})
            time.sleep(.1)

    tools = resolver_tools(root)

    def tunnel(n, *args, ticket="/dev/null"):
        return launch(n, n+".log", "unshare", "--mount", "--uts", "--propagation", "private", "sh", "-ec",
                      'hostname "lab-$1"; shift; '
                      'mount --bind "$1" /run/axis; export PATH="$2:$PATH" AXIS_TEST_DNS="$3"; shift 3; '
                      'if [ "$5" = accept ]; then "$@" < "$0"; set -- "$1" "$2" "$3" "$4" connect; fi; exec "$@"',
                      ticket, n, root/(n+"-run"), tools, root/(n+".dns"), binary, "mesh", "--home", root/n, *args)

    def member_ip(n):
        rows = json.loads(run(n, "peers", "--json"))["members"]
        return next(row["ip"] for row in rows if row["self"])

    def reach(n, dest):
        return sp.run(["ip", "netns", "exec", ns[n], "ping", "-n", "-c1", "-W1", "-I", ips[n], dest],
                      stdout=sp.DEVNULL, stderr=sp.DEVNULL, timeout=3).returncode == 0

    def route(n, dest):
        return cmd("ip", "-n", ns[n], "route", "get", dest)

    # B moves to another subnet: its only way to A's addresses is a default route.
    cmd("ip", "-n", ns["b"], "addr", "flush", "dev", devices["b"])
    cmd("ip", "-n", ns["b"], "addr", "add", "198.18.0.2/24", "dev", devices["b"])
    # W, the outside host, and L, a host on A's LAN. Only A forwards; it masquerades towards W.
    for n, net, peer in (("w", "198.51.100", "tow"), ("l", "192.168.77", "tol")):
        ns[n] = ns["a"][:-1] + n
        cmd("ip", "netns", "add", ns[n])
        cmd("ip", "link", "add", peer, "netns", ns["a"], "type", "veth", "peer", n + "a", "netns", ns[n])
        cmd("ip", "-n", ns["a"], "addr", "add", net + ".1/24", "dev", peer)
        cmd("ip", "-n", ns[n], "addr", "add", net + ".2/24", "dev", n + "a")
        for side, dev in (("a", peer), (n, n + "a"), (n, "lo")):
            cmd("ip", "-n", ns[side], "link", "set", dev, "up")
    cmd("ip", "-n", ns["l"], "route", "add", "default", "via", "192.168.77.1")
    cmd("ip", "netns", "exec", ns["a"], "sysctl", "-qw", "net.ipv4.ip_forward=1")
    nft = ("ip", "netns", "exec", ns["a"], "nft")
    cmd(*nft, "add", "table", "ip", "exit")
    cmd(*nft, "add", "chain", "ip", "exit", "post", "{ type nat hook postrouting priority srcnat; }")
    cmd(*nft, "add", "rule", "ip", "exit", "post", "oifname", "tow", "masquerade")
    try:
        # The exit answers DNS on its member address, as the OpenWrt gateway does on port 53.
        start_exit_dns(launch, "a")
        wait(lambda: "ready" in log("dns"))

        run("a", "create", root/"net", data="fixture\n")
        ips["a"] = member_ip("a")
        # G routes between B's subnet and A's segment; neither end is on-link with the other.
        ns["g"] = ns["a"][:-1] + "g"
        cmd("ip", "netns", "add", ns["g"])
        cmd("ip", "link", "add", "tog", "netns", ns["a"], "type", "veth", "peer", "ga", "netns", ns["g"])
        cmd("ip", "-n", ns["a"], "link", "set", "tog", "master", devices["a"])
        for addr in ("198.18.0.1/24", "192.0.2.9/24"):
            cmd("ip", "-n", ns["g"], "addr", "add", addr, "dev", "ga")
        for side, dev in (("a", "tog"), ("g", "ga"), ("g", "lo")):
            cmd("ip", "-n", ns[side], "link", "set", dev, "up")
        cmd("ip", "netns", "exec", ns["g"], "sysctl", "-qw", "net.ipv4.ip_forward=1")
        cmd("ip", "-n", ns["a"], "route", "add", "198.18.0.0/24", "via", "192.0.2.9")
        cmd("ip", "-n", ns["b"], "route", "add", "default", "via", "198.18.0.1")
        tunnel("a", "connect")
        wait(lambda: "Signed peer routes ready" in log("a"))

        def admit(n):
            ticket = root/(n+".ticket")
            server = launch("a", "invite-"+n+".log", "sh", "-ec",
                            'echo fixture | "$1" mesh --home "$2" invite 20 > "$3"', "mesh", binary, root/"a", ticket)
            wait(lambda: ticket.exists() and ticket.stat().st_size > 0)
            proc = tunnel(n, "accept", ticket=ticket)
            wait(lambda: "Signed peer routes ready" in log(n))
            assert server.wait(timeout=10) == 0
            ips[n] = member_ip(n)
            wait(lambda: not ping(n, n, "a"))
            return proc

        b = admit("b")
        admit("c")
        for client in "bc":
            wait(lambda: any(row["ip"] == ips["a"] and row["name"] == "lab-a"
                             for row in json.loads(run(client, "peers", "--json"))["members"]))
        print("Both clients display the authenticated gateway hostname", flush=True)
        print("Two members joined; B reaches A only through its default route", flush=True)

        run("b", "exit", ips["a"], ok=False)  # not yet a signed exit
        run("a", "set-subnet", ips["a"], "10.0.0.0/8", data="fixture\n", ok=False)  # contains members
        run("a", "set-subnet", ips["a"], "192.168.77.1/24", data="fixture\n", ok=False)  # not a base
        run("a", "set-exit", ips["a"], "192.0.2.1", data="fixture\n")
        run("a", "set-subnet", ips["a"], "192.168.77.0/24", data="fixture\n")
        for n in "bc":
            wait(lambda: any(r["exit"] and r["subnet"] == "192.168.77.0/24"
                             for r in json.loads(run(n, "peers", "--json"))["members"]))
        wait(lambda: reach("c", "192.168.77.2"))
        assert "axis" in route("c", "192.168.77.2") and not reach("c", "198.51.100.2")
        print("Signed subnet routed on C without an exit; outside stays unreachable", flush=True)

        # C comes home and leaves again, without a restart. An unplugged port keeps its address.
        def local(n):
            rows = json.loads(run(n, "peers", "--json"))["members"]
            return next(r["subnetLocal"] for r in rows if r["ip"] == ips["a"])
        assert not local("c") and local("a")
        cmd("ip", "-n", ns["c"], "link", "add", "home", "type", "veth", "peer", "plug")
        cmd("ip", "-n", ns["c"], "addr", "add", "192.168.77.50/24", "dev", "home")
        cmd("ip", "-n", ns["c"], "link", "set", "plug", "up")
        cmd("ip", "-n", ns["c"], "link", "set", "home", "up")
        wait(lambda: "192.168.77.0/24 is no longer routed" in log("c"))
        assert "dev home" in route("c", "192.168.77.2") and local("c") and not ping("c", "c", "a")
        cmd("ip", "-n", ns["c"], "link", "set", "plug", "down")
        wait(lambda: reach("c", "192.168.77.2"))
        assert "axis" in route("c", "192.168.77.2") and not local("c")
        # Another program owns the second half: the session goes on and the subnet is tried again.
        cmd("ip", "-n", ns["c"], "link", "set", "plug", "up")
        wait(lambda: log("c").count("no longer routed") == 2)
        cmd("ip", "-n", ns["c"], "route", "add", "192.168.77.128/25", "dev", "lo")
        cmd("ip", "-n", ns["c"], "link", "del", "home")
        wait(lambda: "Cannot route signed subnet 192.168.77.0/24" in log("c"))
        time.sleep(5)
        assert log("c").count("Cannot route") == 1 and not ping("c", "c", "a")
        assert "axis" not in cmd("ip", "-n", ns["c"], "route", "show", "192.168.77.0/25")
        cmd("ip", "-n", ns["c"], "route", "del", "192.168.77.128/25", "dev", "lo")
        wait(lambda: reach("c", "192.168.77.2"))
        print("Subnet route followed C home, away and past an unplugged port; a foreign route did not end the session",
              flush=True)

        run("b", "exit", ips["a"])
        stop(b)
        delay = float(os.environ.get("LAB_EXIT_DNS_DELAY", "0"))
        if delay:
            cmd(*nft, "add", "chain", "ip", "exit", "wait_dns", "{ type filter hook input priority filter; }")
            cmd(*nft, "add", "rule", "ip", "exit", "wait_dns", "iifname", "axis0", "udp", "dport", "53", "counter", "drop")
        b = tunnel("b", "connect")
        if delay:
            wait(lambda: "Signed peer routes ready" in log("b") and not ping("b", "b", "a"))
            time.sleep(delay)
            assert "packets 0 " not in cmd(*nft, "list", "chain", "ip", "exit", "wait_dns")
            assert b.poll() is None and not ping("b", "b", "a"), log("b")[-600:]
            assert "Routing IPv4 and system DNS" not in log("b")
            cmd(*nft, "flush", "chain", "ip", "exit", "wait_dns")
            print("Member stayed reachable while exit DNS was unavailable", flush=True)
        wait(lambda: "Routing IPv4 and system DNS via " + ips["a"] in log("b"))
        dns = (root/"b.dns").read_text()
        assert ips["a"] in dns, dns
        # Unbound sockets now route A's outer address into the tunnel; Mesh's bound sockets do not.
        assert "axis" in route("b", "192.0.2.1"), route("b", "192.0.2.1")
        wait(lambda: reach("b", "198.51.100.2") and reach("b", "192.168.77.2"))
        time.sleep(6)  # beyond two path probe intervals and a notice: the outer path must hold
        assert reach("b", "198.51.100.2") and not ping("b", "b", "a")
        assert [l for l in log("b").splitlines() if l.startswith(ips["a"] + " IPv")][-1].endswith(" direct")
        print("Exit on B: outside host through NAT, LAN through the subnet, outer path kept on the uplink",
              flush=True)

        # Lose B's entire uplink. Its tunnel and selected exit must survive the
        # gap, then work on a different device, address and gateway in place.
        cmd("ip", "-n", ns["b"], "route", "del", "default")
        cmd("ip", "-n", ns["b"], "link", "set", devices["b"], "down")
        assert not reach("b", "198.51.100.2")
        assert b.poll() is None and "axis" in route("b", "198.51.100.2")
        cmd("ip", "link", "add", "new_b", "netns", ns["b"], "type", "veth",
            "peer", "new_g", "netns", ns["g"])
        for n, last in (("g", 1), ("b", 2)):
            cmd("ip", "-n", ns[n], "addr", "add", f"203.0.113.{last}/24", "dev", "new_"+n)
            cmd("ip", "-n", ns[n], "link", "set", "new_"+n, "up")
        cmd("ip", "-n", ns["a"], "route", "add", "203.0.113.0/24", "via", "192.0.2.9")
        cmd("ip", "-n", ns["b"], "route", "add", "default", "via", "203.0.113.1")
        wait(lambda: reach("b", "198.51.100.2") and reach("b", "192.168.77.2"))
        assert b.poll() is None and "axis" in route("b", "192.0.2.1")
        assert (root/"b.dns").read_text() == dns and not ping("b", "b", "a")
        print("Exit, DNS, member and subnet survived uplink replacement without restart", flush=True)

        run("a", "set-exit", ips["a"], "off", data="fixture\n")
        wait(lambda: "Selected exit withdrawn" in log("b"))
        wait(lambda: not reach("b", "198.51.100.2"))
        assert not ping("b", "b", "a") and reach("b", "192.168.77.2")
        run("a", "set-subnet", ips["a"], "off", data="fixture\n")
        wait(lambda: not reach("c", "192.168.77.2"))
        assert not ping("c", "c", "a")
        print("Withdrawn exit blocks outside traffic; withdrawn subnet is unrouted; members stay reachable",
              flush=True)
    finally:
        for n in "wlg":
            if n in ns:
                sp.run(["ip", "netns", "del", ns[n]], check=False)
