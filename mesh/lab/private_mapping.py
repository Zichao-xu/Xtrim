# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""PCP on an isolated all-private Linux network. Requires TUN, nftables and iproute2.
sudo unshare -m -n --propagation private python3 -B mesh/lab/private_mapping.py ./build/xtrim
"""
import json
import os
import secrets
import socket
import struct
import subprocess as sp
import sys
import tempfile
import time
from contextlib import ExitStack
from pathlib import Path
from time import monotonic as clock

from managed import Managed
from private_fallback import HERE as ECHO, LEASE, TRAFFIC, cmd, inside, stop

# A -- R (NAT + PCP) -- private switch -- B and H. No other links.
A, INNER = "172.23.41.2", "172.23.41.1"
OUTER, B, H = "172.23.42.1", "172.23.42.2", "172.23.42.3"
HUB, OBSERVED, LIFE = 42421, 41046, 12  # same lease as the existing WAN lab
V4 = bytes(10) + b"\xff\xff"


def lease_rules(port):
    # Both clauses disappear on release. A surviving conntrack entry
    # cannot permit any forwarded packets without the lease filter.
    rules = "flush chain ip lab map_in\nflush chain ip lab mapped\n"
    if port:
        rules += f'''add rule ip lab map_in iifname "outside" ip saddr {B} ip daddr {OUTER} udp sport {HUB} udp dport {port} counter dnat to {A}:{HUB}
add rule ip lab mapped iifname "outside" ip saddr {B} ip daddr {A} udp sport {HUB} udp dport {HUB} counter accept
add rule ip lab mapped iifname "inside" ip saddr {A} ip daddr {B} udp sport {HUB} udp dport {HUB} counter accept
'''
    return rules


def pcp():
    # This child may change only the temporary router's own named chains.
    assert os.path.samefile("/proc/self/ns/net", "/run/netns/r")
    assert not cmd("ip", "-4", "route", "show", "default")
    assert {x["ifname"] for x in json.loads(cmd("ip", "-j", "link"))} == {"lo", "inside", "outside"}
    port = 49152 + secrets.randbelow(16384)  # IANA dynamic range, distinct from OBSERVED
    nonce = None
    started = clock()
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind((INNER, 5351))
        print("ready", flush=True)
        while True:
            data, sender = s.recvfrom(1024)
            assert sender[0] == A and len(data) == 60 and data[:4] == bytes((2, 1, 0, 0))
            assert data[8:24] == V4 + socket.inet_aton(A) and data[36:40] == bytes((17, 0, 0, 0))
            internal, suggested = struct.unpack_from("!HH", data, 40)
            life, = struct.unpack_from("!I", data, 4)
            assert internal == HUB and life in (0, LIFE) and suggested in (0, port)
            if nonce is None:
                assert life and not suggested
                nonce = data[24:36]
            assert data[24:36] == nonce
            if not life or not suggested:
                cmd("nft", "-f", "-", data=lease_rules(port if life else None))
            reply = bytearray(data)
            reply[1] = 0x81
            reply[8:24] = struct.pack("!I12x", int(clock()-started))
            reply[42:60] = struct.pack("!H", port) + V4 + socket.inet_aton(OUTER)
            s.sendto(reply, sender)
            print("granted" if life else "removed", port, flush=True)
            if not life:
                return
            s.settimeout(life)


def gateway():
    # A can invite through H's TCP listener and exchange UDP with H.
    # Only B can initiate the mapped flow. No outbound A-B hole punching.
    cmd(*inside("r", "sysctl", "-qw", "net.ipv4.ip_forward=1"))
    cmd(*inside("r", "nft", "-f", "-"), data=f'''add table ip lab
add chain ip lab map_in {{ type nat hook prerouting priority dstnat; policy accept; }}
add chain ip lab post {{ type nat hook postrouting priority srcnat; policy accept; }}
add chain ip lab mapped
add chain ip lab local_in {{ type filter hook input priority filter; policy drop; }}
add chain ip lab transit {{ type filter hook forward priority filter; policy drop; }}
add rule ip lab local_in iifname "inside" ip saddr {A} ip daddr {INNER} udp dport 5351 accept
add rule ip lab transit iifname "inside" ip saddr {A} ip daddr {H} tcp dport 42420 accept
add rule ip lab transit iifname "inside" ip saddr {A} ip daddr {H} udp sport {HUB} udp dport {HUB} accept
add rule ip lab transit iifname "outside" ip saddr {H} ip daddr {A} ct state established accept
add rule ip lab transit ct status dnat jump mapped
add rule ip lab post oifname "outside" ip saddr {A} ip daddr {H} udp sport {HUB} snat to {OUTER}:{OBSERVED}
add rule ip lab post oifname "outside" ip saddr {A} ip daddr {H} tcp dport 42420 snat to {OUTER}
''')


def counts(chain):
    data = json.loads(cmd(*inside("r", "nft", "-j", "list", "chain", "ip", "lab", chain)))
    return [e["counter"]["bytes"] for row in data["nftables"]
            for e in row.get("rule", {}).get("expr", ()) if "counter" in e]


def run(binary):
    assert len(cmd("ip", "-o", "link").splitlines()) == 1 and not cmd("ip", "-4", "route")
    os.umask(0o077)
    os.environ.update(AXIS_HINT_MQTT="", AXIS_INVITE_STUN="", AXIS_MESH_IPV4_ONLY="1",
                      AXIS_MESH_USER="configured", LC_ALL="C")
    cmd("mount", "--make-rprivate", "/")
    cmd("mount", "-t", "tmpfs", "tmpfs", "/run")
    for directory in ("/run/axis", "/run/netns"):
        Path(directory).mkdir()
    live = {}

    def launch(n, name, *args):
        with (root/name).open("w") as log:
            proc = sp.Popen(inside(n, *args), stdout=log, stderr=sp.STDOUT)
        stack.callback(stop, proc)
        return proc

    def wait(test):
        deadline = clock()+2*LEASE
        while True:
            for name, p in live.items():
                assert p.poll() is None, (name, mesh.log(name)[-800:])
            if test():
                return
            if clock() >= deadline:
                raise TimeoutError({k: mesh.log(k)[-800:] for k in live})
            time.sleep(.1)

    def direct():
        return all(any(x["ip"] == ips[dst] and x.get("path") == "direct" for x in mesh.members(src))
                   for src, dst in ("ab", "ba"))

    def progress(label):
        before = counts("mapped")
        assert len(before) == 2
        mark = {name: len(mesh.log(name).splitlines()) for name in ("tcp", "udp")}
        wait(lambda: all(len(mesh.log(k).splitlines()) >= v+5 for k, v in mark.items()) and direct())
        delta = [v-u for u, v in zip(before, counts("mapped"))]
        assert len(delta) == 2 and min(delta) >= 5*1024, delta
        assert all(ips[other] in mesh.handshakes(n) for n, other in ("ab", "ba"))
        print(label, "mapped bytes B-A and A-B", delta, flush=True)

    with ExitStack() as stack:
        root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        for n in "arbh":
            cmd("ip", "netns", "add", n)
            stack.callback(cmd, "ip", "netns", "del", n)
            cmd("ip", "-n", n, "link", "set", "lo", "up")
            (root/(n+"-run")).mkdir()
        cmd("ip", "link", "add", "sw", "type", "bridge")
        cmd("ip", "link", "set", "sw", "up")
        cmd("ip", "link", "add", "field0", "netns", "a", "type", "veth", "peer", "name", "inside", "netns", "r")
        for n, device, ip in (("a", "field0", A), ("r", "inside", INNER), ("r", "outside", OUTER),
                              ("b", "field0", B), ("h", "field0", H)):
            if ip in (OUTER, B, H):
                cmd("ip", "link", "add", n+"1", "type", "veth", "peer", "name", device, "netns", n)
                cmd("ip", "link", "set", n+"1", "master", "sw")
                cmd("ip", "link", "set", n+"1", "up")
            cmd("ip", "-n", n, "addr", "add", ip+"/24", "dev", device)
            cmd("ip", "-n", n, "link", "set", device, "up")
        cmd("ip", "-n", "a", "route", "add", "default", "via", INNER)
        gateway()
        mesh = Managed(binary, root, inside, launch, wait)
        mesh.run("h", "create", root/"net", data="fixture\n")
        for n in "ba":
            server, ticket = mesh.invite("h", n)
            mesh.run(n, "accept", data=ticket.read_text())
            assert server.wait(timeout=LEASE) == 0
        ips = {n: mesh.address(n) for n in "abh"}
        live["pcp"] = launch("r", "pcp.log", sys.executable, "-B", Path(__file__).resolve(), "--pcp")
        wait(lambda: "ready" in mesh.log("pcp"))
        assert not counts("map_in") and not counts("mapped")
        live["h"] = mesh.tunnel("h", "connect", "--share-relay")
        wait(lambda: "Signed peer routes ready" in mesh.log("h"))
        live["b"] = mesh.tunnel("b", "connect")
        live["a"] = mesh.tunnel("a", "connect", "--mapping", "pcp", "--gateway", INNER, "--lease", str(LIFE))
        wait(lambda: all("Member seed connected" in mesh.log(n) for n in "ab"))
        wait(lambda: "outbound and return confirmed" in mesh.log("a") and "pcp lease obtained" in mesh.log("a"))
        wait(lambda: any(line.startswith(ips["a"]+" IPv4 ") and "mapped direct" in line
                         for line in mesh.log("b").splitlines()) and direct())
        assert counts("map_in")[0] > 0
        print("Witness port", OBSERVED, "PCP", mesh.log("pcp").splitlines()[1], flush=True)
        pair = ips["a"], ips["b"]
        live["server"] = launch("b", "server.log", sys.executable, "-B", TRAFFIC, "server", *pair)
        live["echo"] = launch("b", "echo.log", sys.executable, "-B", ECHO, "--echo", *reversed(pair))
        wait(lambda: "ready" in mesh.log("server"))
        live["tcp"] = launch("a", "tcp.log", sys.executable, "-B", TRAFFIC, "client", *pair, "--rekey")
        live["udp"] = launch("a", "udp.log", sys.executable, "-B", ECHO, "--echo", *pair)
        progress("H present")
        stop(live.pop("h"))
        wait(lambda: all("Seed unavailable" in mesh.log(n) for n in "ab"))
        progress("H stopped, same TCP and UDP sockets")
        wait(lambda: mesh.log("pcp").count("granted") >= 2 and mesh.log("a").count("pcp lease obtained") >= 2)
        progress("Renewed")
        for name in ("tcp", "udp", "echo", "server"):
            stop(live.pop(name))
        a, service = live.pop("a"), live.pop("pcp")
        a.terminate()
        assert a.wait(timeout=LEASE) == 0 and service.wait(timeout=LEASE) == 0
        assert "pcp release acknowledged" in mesh.log("a") and "removed" in mesh.log("pcp")
        assert not counts("map_in") and not counts("mapped")
        print("PCP release acknowledged and mapping and forwarding removed", flush=True)


if __name__ == "__main__":
    if not __debug__ or os.geteuid() or any(os.readlink(f"/proc/self/ns/{ns}") ==
            os.readlink(f"/proc/1/ns/{ns}") for ns in ("net", "mnt")):
        raise SystemExit("requires root, assertions and private mount and network namespaces")
    if sys.argv[1:] == ["--pcp"]:
        pcp()
    elif len(sys.argv) == 2:
        run(Path(sys.argv[1]).resolve(strict=True))
    else:
        raise SystemExit(__doc__)
