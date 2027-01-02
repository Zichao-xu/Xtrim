# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Two outbound-only IPv4 NATs. No forwarding exceptions or external uplink."""
import json
import subprocess as sp
import time
import sys
from pathlib import Path


def exercise(app, root, inside, launch, stop, wait, remap, hint_test, no_udp=False):
    from managed import Managed
    mesh = Managed(app, root, inside, launch, wait)
    run, invite, tunnel = mesh.run, mesh.invite, mesh.tunnel
    log, address = mesh.log, mesh.address

    def ping(n, dest):
        return sp.run(inside(n, "ping", "-c1", "-W1", dest), timeout=3,
                      stdout=sp.DEVNULL, stderr=sp.DEVNULL).returncode == 0

    # Fresh homes, no observer and no prior contact. Both incoming paths are closed.
    run("a", "create", root/"cold-net", data="fixture\n", home="cold-a")
    server, token = invite("a", "cold", home="cold-a")
    err = run("b", "accept", data=token.read_text(), home="cold-b", ok=False)
    # A route via the private gateway permits an attempt. Both inbound
    # filters still block the exchange, so neither side may commit a join.
    assert "inviter unreachable" in err and not (root/"cold-b/network").exists(), err
    assert server.poll() is None and len(json.loads(run("a", "peers", "--json", home="cold-a"))["members"]) == 1
    stop(server)
    print("No shared contact: blocked before admission, no phantom membership", flush=True)

    if hint_test:
        import os
        lab = Path(__file__).resolve().parent
        observer = launch("h", "stun.log", sys.executable, lab/"observer.py", "192.0.2.1", "3478")
        broker = launch("h", "broker.log", sys.executable, lab/"hint_broker.py", "192.0.2.1")
        wait(lambda: "ready" in log("broker"))
        os.environ["AXIS_INVITE_STUN"] = "192.0.2.1:3478"
        run("a", "create", root/"net", data="fixture\n")
        conflict = launch("h", "different.log", sys.executable, lab/"observer.py",
                          "192.0.2.1", "3479", "different")
        os.environ["AXIS_INVITE_STUN"] += ",192.0.2.1:3479"
        server, token = invite("a", "different-port")
        assert token.read_text().startswith("41584936")
        assert "mapping differs" in log("different-port-invite")
        stop(server)
        stop(conflict)
        split = launch("h", "split.log", sys.executable, lab/"observer.py",
                       "192.0.2.1", "3479", "split")
        server, token = invite("a", "two-exits")
        assert token.read_text().startswith("41584938")
        assert "testing port-preserving candidate" in log("two-exits-invite")
        assert bytes.fromhex(token.read_text())[-4:] != bytes([198, 51, 100, 33])
        stop(server)
        stop(split)
        # Leave the second observer unavailable to test partial failure.
        server, token = invite("a", "only")
        assert token.read_text().startswith("41584938")
        err = run("b", "accept", data=token.read_text(), home="only-b", ok=False)
        assert "unreachable" in err and not (root/"only-b/network").exists()
        stop(server)
        print("STUN alone failed on two inbound filters as expected", flush=True)
        os.environ["AXIS_HINT_MQTT"] = "192.0.2.1:1884,192.0.2.1:1883"
        server, token = invite("a", "both")
        b = tunnel("b", "connect", ticket=token)
        wait(lambda: "Signed peer routes ready" in log("b"))
        assert server.wait(timeout=6) == 0
        assert "Authenticated address hint" in log("both-invite")
        assert "Invitation delivered over UDP" in log("b")
        # Simulate a slow adapter startup after the recipient starts.
        time.sleep(16)
        a = tunnel("a", "connect")
        wait(lambda: "Signed peer routes ready" in log("a"))
        aa, ba = address("a"), address("b")
        wait(lambda: ping("a", ba) and ping("b", aa))
        assert all("Authenticated address hint" in log(n) for n in "ab")
        if no_udp:
            # B moves to a network that drops UDP and gives every TCP connection a random port.
            stop(a)
            stop(b)
            for n in "ab":
                (root/n/"last-paths").unlink(missing_ok=True)
            for rule in (("forward", "meta", "l4proto", "udp", "counter", "drop"),
                         ("post", "oifname", "sh", "meta", "l4proto", "tcp", "masquerade", "fully-random")):
                sp.run(inside("s", "nft", "insert", "rule", "ip", "nat", *rule), check=True)
            launch("h", "tcp-stun.log", sys.executable, lab/"observer.py", "192.0.2.1", "443", "tcp")
            wait(lambda: "ready" in log("tcp-stun"))
            os.environ["AXIS_TCP_STUN"] = "192.0.2.1:443"
            began = time.monotonic()
            tunnel("a", "connect")
            tunnel("b", "connect")
            wait(lambda: ping("a", ba) and ping("b", aa), 60)
            took = time.monotonic() - began
            assert all("TCP dials met" in log(n) and "TCP direct" in log(n) for n in "ab")
            assert ba+" IPv4" not in log("a") and aa+" IPv4" not in log("b")
            print(f"No UDP at one end: direct TCP after {took:.1f} s", flush=True)
        stop(observer)
        stop(broker)
        launch("b", "server.log", sys.executable, lab/"traffic.py", "server", aa, ba)
        wait(lambda: "ready" in log("server"))
        live = launch("a", "flow.log", sys.executable, lab/"traffic.py", "client", aa, ba)
        wait(lambda: len(log("flow").splitlines()) >= 100)
        assert live.poll() is None and ping("a", ba) and ping("b", aa)
        print("Encrypted hints: UDP admission, both directions and 100 echoes after shutdown")
        return

    # Prepare a real existing volunteer and an administrator behind NAT.
    # A joins H by invitation and restores management with its own local roster.
    run("h", "create", root/"net", data="fixture\n")
    h = tunnel("h", "connect", "--share-invites")
    wait(lambda: "Signed peer routes ready" in log("h"))
    server, token = invite("h", "first")
    a = tunnel("a", "connect", ticket=token)
    wait(lambda: "Signed peer routes ready" in log("a"))
    assert server.wait(timeout=6) == 0
    ha = address("h")
    wait(lambda: ping("a", ha))
    stop(a)
    run("a", "recover", root/"h/admin.vault", data="fixture\n")
    (root/"a/invite-helper").unlink(missing_ok=True)  # discard the previous session notice
    tunnel("a", "connect")
    # An immediate restart can overlap the previous confirmation cache
    # (one 15-second lease). Also allow the new tunnel and helper notice.
    wait(lambda: (root/"a/invite-helper").exists() and ping("a", ha), 30)
    assert not (root/"b").exists()
    server, token = invite("a", "second")
    assert token.read_text().startswith("41584937"), "volunteer registration failed"
    # An invalid bearer must not consume a real invitation.
    wrong = bytearray.fromhex(token.read_text())
    wrong[4 + 8 + 32] ^= 1
    run("b", "accept", data=wrong.hex()+"\n", home="forged", ok=False)
    assert not (root/"forged/network").exists() and server.poll() is None
    assert len(json.loads(run("a", "peers", "--json"))["members"]) == 2
    tunnel("b", "connect", ticket=token)
    wait(lambda: "Signed peer routes ready" in log("b"))
    assert server.wait(timeout=6) == 0
    assert "Invitation delivered through a consenting member" in log("b")
    aa, ba = address("a"), address("b")
    wait(lambda: ping("a", ba) and ping("b", aa), 30)
    traffic = Path(__file__).with_name("traffic.py")
    launch("b", "server.log", sys.executable, traffic, "server", aa, ba)
    wait(lambda: "ready" in log("server"))
    live = launch("a", "flow.log", sys.executable, traffic, "client", aa, ba)
    wait(lambda: len(log("flow").splitlines()) >= 50)
    print("Invitation only: bidirectional traffic across two filtering NATs", flush=True)
    if remap:
        wait(lambda: "member relay received ciphertext" in log("b"))
        print("Endpoint-dependent mapping: verified member relay", flush=True)
        if "--invite-private" in sys.argv:
            # An unrelated link notification must not move the relay's
            # validated source to the primary address of its other NIC.
            sp.run(inside("h", "ip", "addr", "add", "172.26.0.1/32", "dev", "lo"), check=True)
            sp.run(inside("h", "ip", "addr", "del", "172.26.0.1/32", "dev", "lo"), check=True)
            wait(lambda: ping("a", ba) and ping("b", aa))
    else:
        wait(lambda: ba+" IPv4" in log("a") and aa+" IPv4" in log("b"))
        stop(h)
        time.sleep(2)
        assert ping("a", ba) and ping("b", aa)
        print("Direct traversal survived volunteer shutdown", flush=True)
    before = len(log("flow").splitlines())
    wait(lambda: len(log("flow").splitlines()) >= before + 50)
    assert live.poll() is None
    if remap:
        for node, dst in (("a", ba), ("b", aa)):
            assert dst+" IPv4" not in log(node) and dst+" TCP direct" not in log(node)
            assert "member relay received ciphertext" in log(node)
            assert "outbound and return confirmed" in log(node)
    print("100 or more verified 1024-byte TCP echoes without reconnect", flush=True)
