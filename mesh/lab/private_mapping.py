# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""PCP, NAT-PMP and UPnP on an isolated all-private Linux network. Requires TUN, nftables and iproute2.
sudo unshare -m -n --propagation private python3 -B mesh/lab/private_mapping.py ./build/xtrim
Append --pmp, --upnp (IGD 2), --igd1 or --auto (only IGD 2 responds). Default: PCP.
Add --no-stream to any mode to reject relay TCP before either client starts.
--rotate --no-stream starts with PCP, then only NAT-PMP on a new port.
"""
import argparse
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

# A -- R (NAT + mapping) -- private switch -- B and H. No other links.
A, INNER = "172.23.41.2", "172.23.41.1"
OUTER, B, H = "172.23.42.1", "172.23.42.2", "172.23.42.3"
HUB, OBSERVED, LIFE = 42421, 41046, 12  # same lease as the existing WAN lab
SSDP = "239.255.255.250"  # UPnP discovery group, scoped to A-R
MODES = ("pcp", "pmp", "upnp", "igd1", "auto", "rotate")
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


def udp_mapping(mode, port, apply):
    nonce = None
    started = clock()
    expiry = None
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind((INNER, 5351))
        print("ready", flush=True)
        while True:
            rotating = mode == "rotate" and expiry is not None
            if rotating:
                s.settimeout(max(0, expiry-clock()))
            try:
                request = s.recvfrom(1024)
            except (BlockingIOError, socket.timeout):
                if not rotating:
                    raise
                request = None
            # recvfrom may wake for the new request and the expiry in
            # the same tick. Honor the deadline before parsing that packet.
            if rotating and clock() >= expiry:
                apply(0)
                assert "accept" not in cmd("nft", "list", "chain", "ip", "lab", "mapped")
                print("PCP expired", port, flush=True)
                port ^= 1
                # No existing NAT tuple may carry traffic after the cut.
                # Give only the new port and its return path a fresh zone.
                cmd("nft", "-f", "-", data=f'''add chain ip lab fresh {{ type filter hook prerouting priority raw; policy accept; }}
add rule ip lab fresh ip saddr {B} ip daddr {OUTER} udp dport != {port} counter drop
add rule ip lab fresh ip saddr {B} ip daddr {OUTER} udp dport {port} ct zone set 1
add rule ip lab fresh ip saddr {A} ip daddr {B} udp dport {HUB} ct zone set 1
''')
                mode = "pmp"
                s.settimeout(2*LEASE)
            if not request:
                continue
            data, sender = request
            assert sender[0] == A
            epoch = int(clock()-started)
            if expiry is not None and data[:2] == bytes((2, 1)):
                print("PCP unavailable", flush=True)
                continue
            if mode == "pmp":
                if data == bytes(2):  # NAT-PMP external address request
                    s.sendto(struct.pack("!BBHI4s", 0, 128, 0, epoch, socket.inet_aton(OUTER)), sender)
                    continue
                assert len(data) == 12 and data[:4] == bytes((0, 1, 0, 0))
                internal, suggested, life = struct.unpack_from("!HHI", data, 4)
                reply = struct.pack("!BBHIHHI", 0, 129, 0, epoch, internal, port if life else 0, life)
            else:
                assert len(data) == 60 and data[:4] == bytes((2, 1, 0, 0))
                assert data[8:24] == V4 + socket.inet_aton(A) and data[36:40] == bytes((17, 0, 0, 0))
                internal, suggested = struct.unpack_from("!HH", data, 40)
                life, = struct.unpack_from("!I", data, 4)
                if nonce is None:
                    assert life and not suggested
                    nonce = data[24:36]
                assert data[24:36] == nonce
                reply = bytearray(data)
                reply[1] = 0x81
                reply[8:24] = struct.pack("!I12x", epoch)
                reply[42:60] = struct.pack("!H", port) + V4 + socket.inet_aton(OUTER)
            assert internal == HUB and suggested in (0, port)
            apply(life, port)
            if mode == "rotate":
                expiry = clock()+life
            s.sendto(reply, sender)
            if not life:
                return
            s.settimeout(life)


def soap(service, action, data, apply):
    from xml.etree import ElementTree
    envelope = "http://schemas.xmlsoap.org/soap/envelope/"
    request = ElementTree.fromstring(data).find("{"+envelope+"}Body")[0]
    assert request.tag == "{"+service+"}"+action
    result = ""
    if action == "GetExternalIPAddress":
        result = f"<NewExternalIPAddress>{OUTER}</NewExternalIPAddress>"
    else:
        fields = {item.tag: item.text or "" for item in request}
        assert action in ("AddPortMapping", "DeletePortMapping")
        assert fields["NewProtocol"] == "UDP" and fields["NewExternalPort"] == str(HUB)
        assert not fields.get("NewRemoteHost")
        if action == "AddPortMapping":
            assert fields["NewInternalClient"] == A and fields["NewInternalPort"] == str(HUB)
            assert fields["NewEnabled"] == "1" and fields["NewLeaseDuration"] == str(LIFE)
            apply(LIFE)
        else:
            apply(0)
    return (f'<s:Envelope xmlns:s="{envelope}"><s:Body><u:{action}Response xmlns:u="{service}">'
            f'{result}</u:{action}Response></s:Body></s:Envelope>').encode()


def igd(version, apply):
    from http.client import parse_headers
    from select import select
    service = f"urn:schemas-upnp-org:service:WANIPConnection:{version}"
    target = "urn:schemas-upnp-org:device:InternetGatewayDevice:1"  # miniupnpc searches for v1
    document = (f'<root xmlns="urn:schemas-upnp-org:device-1-0"><device><deviceType>{target[:-1]}{version}'
                f'</deviceType><serviceList><service><serviceType>{service}</serviceType>'
                '<controlURL>/control</controlURL><SCPDURL>/wan.xml</SCPDURL></service>'
                '</serviceList></device></root>').encode()
    # Only the standard SSDP multicast search is received on the isolated
    # A-R link. All unicast replies and HTTP requests use R's inside address.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as ssdp, socket.socket() as http:
        ssdp.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, b"inside\0")
        ssdp.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP,
                       socket.inet_aton(SSDP) + socket.inet_aton(INNER))
        ssdp.bind((SSDP, 1900))
        http.bind((INNER, 0))
        http.listen()
        port = http.getsockname()[1]
        cmd("nft", "-f", "-", data=f'add rule ip lab local_in iifname "inside" ip saddr {A} ip daddr {INNER} tcp dport {port} accept\n')
        print("ready", flush=True)
        while True:
            ready, _, _ = select([ssdp, http], [], [], 2*LEASE)
            assert ready, "no IGD request"
            if ssdp in ready:
                query, sender = ssdp.recvfrom(2048)
                assert sender[0] == A and query.startswith(b"M-SEARCH ")
                if f"ST: {target}\r\n".encode() not in query:
                    continue
                response = (f"HTTP/1.1 200 OK\r\nST: {target}\r\nUSN: uuid:lab::{target}\r\n"
                            f"LOCATION: http://{INNER}:{port}/root.xml\r\n\r\n")
                ssdp.sendto(response.encode(), sender)
                continue
            client, sender = http.accept()
            with client, client.makefile("rb") as stream:
                assert sender[0] == A
                client.settimeout(LIFE)
                method, path, _ = stream.readline().split()
                headers = parse_headers(stream)
                if method == b"GET" and path == b"/root.xml":
                    payload, action = document, ""
                else:
                    assert method == b"POST" and path == b"/control"
                    namespace, action = headers["SOAPAction"].strip('"').split("#")
                    assert namespace == service
                    payload = soap(service, action, stream.read(int(headers["Content-Length"])), apply)
                client.sendall((f"HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\nContent-Length: {len(payload)}\r\n"
                                "Connection: close\r\n\r\n").encode() + payload)
                if action == "DeletePortMapping":
                    return


def router(mode):
    # This child may change only the temporary router's own named chains.
    assert os.path.samefile("/proc/self/ns/net", "/run/netns/r")
    assert not cmd("ip", "-4", "route", "show", "default")
    assert {x["ifname"] for x in json.loads(cmd("ip", "-j", "link"))} == {"lo", "inside", "outside"}
    # AddPortMapping asks for an exact external port. PCP and NAT-PMP
    # can assign a different one. All three differ from the witness.
    udp = mode in ("pcp", "pmp", "rotate")
    port = 49152 + secrets.randbelow(16384) if udp else HUB
    active = False

    def apply(life, port=port):
        nonlocal active
        assert life in (0, LIFE) and (life or active)
        if bool(life) != active:
            cmd("nft", "-f", "-", data=lease_rules(port if life else None))
        print("removed" if not life else "renewed" if active else "granted", port, flush=True)
        active = bool(life)

    if udp:
        udp_mapping(mode, port, apply)
    else:
        igd(1 if mode == "igd1" else 2, apply)


def gateway(mode):
    # A can invite through H's TCP listener and exchange UDP with H.
    # Only B can initiate the mapped flow. No outbound A-B hole punching.
    cmd(*inside("r", "sysctl", "-qw", "net.ipv4.ip_forward=1"))
    request = f"{INNER} udp dport 5351" if mode in ("pcp", "pmp", "rotate") else f"{SSDP} udp dport 1900"
    cmd(*inside("r", "nft", "-f", "-"), data=f'''add table ip lab
add chain ip lab map_in {{ type nat hook prerouting priority dstnat; policy accept; }}
add chain ip lab post {{ type nat hook postrouting priority srcnat; policy accept; }}
add chain ip lab mapped
add chain ip lab local_in {{ type filter hook input priority filter; policy drop; }}
add chain ip lab transit {{ type filter hook forward priority filter; policy drop; }}
add rule ip lab local_in iifname "inside" ip saddr {A} ip daddr {request} accept
add rule ip lab transit iifname "inside" ip saddr {A} ip daddr {H} tcp dport 42420 accept
add rule ip lab transit iifname "inside" ip saddr {A} ip daddr {H} udp sport {HUB} udp dport {HUB} accept
add rule ip lab transit iifname "outside" ip saddr {H} ip daddr {A} ct state established accept
add rule ip lab transit ct status dnat jump mapped
add rule ip lab post oifname "outside" ip saddr {A} ip daddr {H} udp sport {HUB} snat to {OUTER}:{OBSERVED}
add rule ip lab post oifname "outside" ip saddr {A} ip daddr {H} tcp dport 42420 snat to {OUTER}
''')


def counts(chain, node="r", field="bytes"):
    data = json.loads(cmd(*inside(node, "nft", "-j", "list", "chain", "ip", "lab", chain)))
    return [e["counter"][field] for row in data["nftables"]
            for e in row.get("rule", {}).get("expr", ()) if "counter" in e]


def deny_stream(ips):
    # H still offers the member relay. Reject the inner SYNs separately so
    # an absent listener or one missing client cannot pass as a blocked relay.
    rules = ["add table ip lab", "add chain ip lab denied { type filter hook input priority filter; policy accept; }"]
    block = f'add rule ip lab denied iifname "axis0" ip daddr {ips["h"]} tcp dport {HUB}'
    for n in "ab":
        rules.append(f'{block} ip saddr {ips[n]} tcp flags & (syn | ack) == syn counter reject with tcp reset')
    rules.append(block + " drop")
    cmd(*inside("h", "nft", "-f", "-"), data="\n".join(rules)+"\n")


def listening(ip):
    local = f'{int.from_bytes(socket.inet_aton(ip), sys.byteorder):08X}:{HUB:04X}'
    table = cmd(*inside("h", "cat", "/proc/net/tcp"))
    states = [line.split()[3] for line in table.splitlines() if line.split()[1] == local]
    assert not states or states == ["0A"], ("unexpected inner TCP session on H", states)
    return bool(states)


def run(binary, mode, no_stream, pinned):
    method = "upnp" if mode == "igd1" else mode
    result = "upnp" if mode == "auto" else method
    if mode == "rotate":
        method, result = "auto", "pcp"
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

    def no_relay():
        for n in "ab":
            log = mesh.log(n)
            assert "Member seed connected" not in log and "member relay received ciphertext" not in log, n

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
        gateway(mode)
        mesh = Managed(binary, root, inside, launch, wait)
        mesh.run("h", "create", root/"net", data="fixture\n")
        for n in "ba":
            server, ticket = mesh.invite("h", n)
            mesh.run(n, "accept", data=ticket.read_text())
            assert server.wait(timeout=LEASE) == 0
        ips = {n: mesh.address(n) for n in "abh"}
        live["router"] = launch("r", "router.log", sys.executable, "-B", Path(__file__).resolve(), "--router", mode)
        wait(lambda: "ready" in mesh.log("router"))
        assert not counts("map_in") and not counts("mapped")
        if no_stream:
            deny_stream(ips)
        live["h"] = mesh.tunnel("h", "connect", "--share-relay")
        wait(lambda: "Signed peer routes ready" in mesh.log("h"))
        if no_stream:
            wait(lambda: listening(ips["h"]))
        helper = ("--via-member", ips["h"]) if pinned else ()
        live["b"] = mesh.tunnel("b", "connect", *helper)
        live["a"] = mesh.tunnel("a", "connect", "--mapping", method, "--gateway", INNER, "--lease", str(LIFE), *helper)
        if no_stream:
            def blocked():
                hits = counts("denied", "h", "packets")
                return len(hits) == 2 and min(hits) > 0
            wait(blocked)
            witness = "Paired mapping witness confirmed"
        else:
            wait(lambda: all("Member seed connected" in mesh.log(n) for n in "ab"))
            witness = "outbound and return confirmed"
        wait(lambda: witness in mesh.log("a") and result+" lease obtained" in mesh.log("a"))
        wait(lambda: any(line.startswith(ips["a"]+" IPv4 ") and "mapped direct" in line
                         for line in mesh.log("b").splitlines()) and direct())
        assert counts("map_in")[0] > 0
        if result == "upnp":
            assert "IGD WANIPConnection v"+("1" if mode == "igd1" else "2") in mesh.log("a")
        if mode == "auto":
            log = mesh.log("a")
            assert log.index("pcp mapping unavailable") < log.index("pmp mapping unavailable") < log.index("upnp lease obtained")
        print("Witness port", OBSERVED, mode, mesh.log("router").splitlines()[1], flush=True)
        pair = ips["a"], ips["b"]
        live["server"] = launch("b", "server.log", sys.executable, "-B", TRAFFIC, "server", *pair)
        live["echo"] = launch("b", "echo.log", sys.executable, "-B", ECHO, "--echo", *reversed(pair))
        wait(lambda: "ready" in mesh.log("server"))
        live["tcp"] = launch("a", "tcp.log", sys.executable, "-B", TRAFFIC, "client", *pair, "--rekey")
        live["udp"] = launch("a", "udp.log", sys.executable, "-B", ECHO, "--echo", *pair)
        progress("H present")
        if no_stream:
            hits = counts("denied", "h", "packets")
            assert len(hits) == 2 and min(hits) > 0 and listening(ips["h"]), hits
            assert all(ips["h"] in mesh.handshakes(n) for n in "ab")
            no_relay()
            print(witness, "H rejected inner TCP SYNs from A and B", hits, flush=True)
        if mode == "rotate":
            assert "PCP expired" not in mesh.log("router")
            wait(lambda: "PCP expired" in mesh.log("router"))
            assert "PCP unavailable" in mesh.log("router").split("PCP expired")[0]
            print("Old PCP mapping gone, waiting for NAT-PMP", flush=True)
            result = "pmp"
            wait(lambda: "pmp lease obtained" in mesh.log("a"))
            ports = [int(s.split()[1]) for s in mesh.log("router").splitlines() if s.startswith("granted ")]
            assert len(ports) == 2 and ports[0] != ports[1], ports
            # A fast handoff can stop using the old port immediately.
            # Prove the old route is blocked with our own test datagram.
            retired = counts("fresh")[0]
            cmd(*inside("b", sys.executable, "-c",
                        "import socket,sys; s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); "
                        "s.sendto(b'retired',(sys.argv[1],int(sys.argv[2])))", OUTER, str(ports[0])))
            assert counts("fresh")[0] > retired
            progress("NAT-PMP replaced PCP")
            assert counts("map_in")[0] > 0
            print("Two distinct grants, old port blocked", ports, flush=True)
        stop(live.pop("h"))
        if not no_stream:
            wait(lambda: all("Seed unavailable" in mesh.log(n) for n in "ab"))
        progress("H stopped, same TCP and UDP sockets")
        grants = mesh.log("a").count(result+" lease obtained")
        wait(lambda: "renewed" in mesh.log("router") and mesh.log("a").count(result+" lease obtained") > grants)
        progress("Renewed")
        for name in ("tcp", "udp", "echo", "server"):
            stop(live.pop(name))
        a, service = live.pop("a"), live.pop("router")
        a.terminate()
        assert a.wait(timeout=LEASE) == 0 and service.wait(timeout=LEASE) == 0
        assert result+" release acknowledged" in mesh.log("a") and "removed" in mesh.log("router")
        assert not counts("map_in") and not counts("mapped")
        if no_stream:
            no_relay()
            print("No relay login or forwarded records from either client", flush=True)
        print(mode, "release acknowledged, mapping and forwarding removed", flush=True)


if __name__ == "__main__":
    if not __debug__ or os.geteuid() or any(os.readlink(f"/proc/self/ns/{ns}") ==
            os.readlink(f"/proc/1/ns/{ns}") for ns in ("net", "mnt")):
        raise SystemExit("requires root, assertions and private mount and network namespaces")
    if len(sys.argv) == 3 and sys.argv[1] == "--router" and sys.argv[2] in MODES:
        router(sys.argv[2])
    else:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument("binary", type=Path)
        parser.add_argument("--no-stream", action="store_true")
        parser.add_argument("--via-member", action="store_true")
        choices = parser.add_mutually_exclusive_group()
        for mode in MODES:
            choices.add_argument("--"+mode, dest="mode", action="store_const", const=mode)
        args = parser.parse_args()
        run(args.binary.resolve(strict=True), args.mode or "pcp", args.no_stream, args.via_member)
