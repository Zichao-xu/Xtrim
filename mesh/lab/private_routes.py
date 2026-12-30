# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Two RFC1918 /24s, no NAT or discovery services. Use three.py's two veth pairs."""
import os
import sys
import time
from pathlib import Path

from managed import Managed


def exercise(binary, root, ns, cmd, inside, launch, stop, ping):
    os.environ.update(AXIS_INVITE_STUN="", AXIS_HINT_MQTT="", AXIS_MESH_IPV4_ONLY="1")

    def wait(test):
        end = time.monotonic() + 2 * 15  # two path leases, as in the WAN lab
        while not test():
            if time.monotonic() >= end:
                raise TimeoutError("private routed Mesh")
            time.sleep(.1)

    def ip(n, *args):
        return cmd("ip", "-n", ns[n], *args)

    def address(n, dev, addr):
        ip(n, "addr", "add", addr+"/24", "dev", dev)
        ip(n, "link", "set", dev, "up")

    def reachable(ips):
        return not ping("b", "b", "c", ips) and not ping("c", "c", "b", ips)

    # B stays put. Move the far end of its veth between router A and member C.
    # C is either one hop away via A or directly on B's LAN without a gateway.
    cmd(*inside("a", "sysctl", "-qw", "net.ipv4.ip_forward=1"))
    address("b", "ba", "172.23.41.2")
    address("a", "ac", "172.23.42.1")
    assert not ip("a", "route", "show", "default")

    def routed():
        address("a", "ab", "172.23.41.1")
        address("c", "ca", "172.23.42.3")
        ip("b", "route", "add", "default", "via", "172.23.41.1")
        ip("c", "route", "add", "default", "via", "172.23.42.1")
        wait(lambda: reachable({"b": "172.23.41.2", "c": "172.23.42.3"}))

    def local():
        for n in "bc":
            ip(n, "route", "del", "default")
        ip("c", "addr", "del", "172.23.42.3/24", "dev", "ca")
        ip("a", "addr", "del", "172.23.41.1/24", "dev", "ab")
        ip("a", "link", "set", "ab", "netns", ns["c"])
        address("c", "ab", "172.23.41.3")
        wait(lambda: reachable({"b": "172.23.41.2", "c": "172.23.41.3"}))

    def join(folder):
        # Independent groups: the second admission cannot inherit a working hint.
        for n in "bc":
            (folder/(n+"-run")).mkdir(parents=True, exist_ok=True)
        mesh = Managed(binary, folder, inside, lambda n, log, *args: launch(n, folder/log, *args), wait)
        mesh.run("b", "create", folder/"net", data="fixture\n")
        issuer = mesh.tunnel("b", "connect")
        wait(lambda: "Signed peer routes ready" in mesh.log("b"))
        # In the LAN case axis0 is already present when B issues its invitation.
        member = mesh.enroll("c", "b")
        ips = {n: mesh.address(n) for n in "bc"}
        wait(lambda: reachable(ips))
        return issuer, member, ips

    routed()
    b, c, _ = join(root/"cold")
    stop(c)
    stop(b)
    print("Cold admission and bidirectional member traffic across routed private /24s", flush=True)

    local()
    b, c, ips = join(root)
    traffic = Path(__file__).with_name("traffic.py")
    server = launch("c", "echo.log", sys.executable, traffic, "server", ips["b"], ips["c"])
    wait(lambda: "ready" in (root/"echo.log").read_text())
    client = launch("b", "stream.log", sys.executable, traffic, "client", ips["b"], ips["c"])

    def check(label):
        wait(lambda: reachable(ips))
        before = (root/"stream.log").stat().st_size
        wait(lambda: (root/"stream.log").stat().st_size > before)
        assert all(p.poll() is None for p in (b, c, client, server)), label
        print(label, "bidirectional ping and the original TCP stream passed", flush=True)

    check("Invitation on a gateway-free LAN with the tunnel up:")
    ip("c", "addr", "del", "172.23.41.3/24", "dev", "ab")
    ip("c", "link", "set", "ab", "netns", ns["a"])
    routed()
    check("Moved to the other private /24:")
    local()
    check("Returned to the original LAN:")
