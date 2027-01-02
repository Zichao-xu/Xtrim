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


def introduce(binary, root, ns, cmd, inside, launch, stop, ping, devices, subnet):
    """Both addresses become stale together. Only the common member can help."""
    os.environ.update(AXIS_INVITE_STUN="", AXIS_HINT_MQTT="", AXIS_MESH_IPV4_ONLY="1")

    def wait(test):
        deadline = time.monotonic() + 30
        while not test():
            if time.monotonic() >= deadline:
                raise TimeoutError("private member introduction")
            time.sleep(.1)

    mesh = Managed(binary, root, inside, launch, wait)
    mesh.run("a", "create", root/"net", data="fixture\n")
    helper = mesh.tunnel("a", "connect")
    wait(lambda: "Signed peer routes ready" in mesh.log("a"))
    endpoints = [mesh.enroll(n,"a") for n in "bc"]
    wait(lambda: all(len(mesh.members(n))==3 for n in "abc"))
    addresses = {n:mesh.address(n) for n in "abc"}
    def both():
        return all(not ping(n,n,peer,addresses) for n,peer in ("bc","cb"))
    wait(both)
    for n in "abc":
        for rule in (("add","table","ip","local_test"),
                     ("add","chain","ip","local_test","out","{ type filter hook output priority filter; }"),
                     ("add","rule","ip","local_test","out","ip","daddr",subnet+".255","counter","drop")):
            cmd(*inside(n,"nft",*rule))
    # Remove both old addresses before adding either new one, so a
    # last packet sent to an old address cannot reveal a new source.
    for n in "bc":
        cmd("ip","-n",ns[n],"addr","flush","dev",devices[n],"scope","global")
    start=time.monotonic()
    for i,n in enumerate("bc",12):
        cmd("ip","-n",ns[n],"addr","add",f"{subnet}.{i}/24","dev",devices[n])
    wait(lambda: all(not ping(n,n,"a",addresses) for n in "bc"))
    if os.getenv("LAB_EXPECT_STALE"):
        while time.monotonic() < start+16:
            assert not both()
        print("Negative control: both can reach A but not each other")
        return
    wait(both)
    print(f"Recovered after simultaneous renumbering in {time.monotonic()-start:.3f}s",flush=True)
    stop(helper)
    wait(both)
    traffic = Path(__file__).with_name("traffic.py")
    server = launch("c","echo.log",sys.executable,traffic,"server",addresses["b"],addresses["c"])
    wait(lambda: "ready" in mesh.log("echo"))
    flow = launch("b","stream.log",sys.executable,traffic,"client",addresses["b"],addresses["c"])
    wait(lambda: len(mesh.log("stream").splitlines()) >= 50)
    assert all(p.poll() is None for p in [*endpoints,server,flow])
    assert all("member relay received ciphertext" not in mesh.log(n) for n in "bc")
    print("50 TCP echoes after the ordinary helper exited, without public discovery or LAN broadcast")
    def status(peer):
        code = next(row.get("connection") for row in mesh.members("c") if row["ip"] == addresses[peer])
        row = next(line for line in mesh.run("c","peers").splitlines() if line.startswith(addresses[peer]+" "))
        expected = {"searching":"Unreachable", "connected":"Connected (direct)", "no-uplink":"No local network"}
        return code if code in expected and row.endswith(expected[code]) else None

    def menu(*expected):
        # Enter the binary's actual terminal UI. Bind the existing test
        # home inside a new private mount namespace only.
        import fcntl, pty, select, struct, subprocess, termios
        master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 40, 80, 0, 0))
        command = inside("c", "unshare", "--mount", "--propagation", "private", "sh", "-ec",
                         'mount -t tmpfs tmpfs /var/lib; mkdir /var/lib/xtrim; '
                         'mount --bind "$1" /var/lib/xtrim; exec "$2" tui',
                         "lab", root/"c", binary)
        proc = subprocess.Popen(command, stdin=slave, stdout=slave, stderr=slave)
        try:
            for keys, text in ((b"", "m Menu"), (b"m", "Mesh member connections"),
                               (b"O", "Enter Back"), (b"\r", "Mesh member connections"),
                               (b"b", "m Menu"), (b"q", "\x1b[?1049l")):
                os.write(master, keys)
                screen = b""
                end = time.monotonic()+4
                while text.encode() not in screen and time.monotonic() < end:
                    if select.select([master], [], [], .1)[0]:
                        screen += os.read(master, 8192)
                assert text.encode() in screen, text
                if keys == b"O":
                    assert b"Action complete" in screen and b"offline" not in screen.lower()
                    assert b"Member IP" in screen and b"member ID" not in screen
                    assert all(s.encode() in screen for s in expected), expected
            assert proc.wait(timeout=4) == 0
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)
            os.close(slave)
        print("Mesh member connections menu verified", *expected, flush=True)

    wait(lambda: status("a") == "searching" and status("b") == "connected")
    menu("Unreachable", "Connected (direct)")
    cmd("ip", "-n", ns["c"], "link", "set", devices["c"], "down")
    wait(lambda: all(status(n) == "no-uplink" for n in "ab"))
    menu("No local network")
    stamp = len(mesh.log("stream").splitlines())
    cmd("ip", "-n", ns["c"], "link", "set", devices["c"], "up")
    wait(lambda: status("b") == "connected" and len(mesh.log("stream").splitlines()) > stamp)
    menu("Connected (direct)")
    assert flow.poll() is None
    print("Live peers distinguished searching, no-uplink and connected on the same stream")
