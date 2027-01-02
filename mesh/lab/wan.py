# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Format 7 invitations, member relays and path changes on isolated Linux networks."""

import os
import subprocess as sp
import sys
import tempfile
import time
from contextlib import ExitStack
from pathlib import Path

# Isolated lab: no public discovery services unless a case sets its own fixtures.
os.environ.setdefault("AXIS_INVITE_STUN", "")
os.environ.setdefault("AXIS_HINT_MQTT", "")

invitations = ("invite-nat", "invite-remap", "invite-private", "invite-hints", "no-udp")
leases = ("pcp", "pmp", "upnp", "igd1", "auto", "nested", "recovery")
modes = invitations + leases + (
    "v6", "dual", "routed", "tcp", "reflexive", "remap", "member", "reverse", "rekey", "rekey-nat",
    "diagnostics", "idle", "roam", "hairpin", "ice", "multi", "turn", "readdress", "introduce",
)
if not __debug__ or not (len(sys.argv) == 2 or
                         len(sys.argv) == 3 and sys.argv[2] in ["--"+m for m in modes]):
    raise SystemExit("Run as root: wan.py PATH_TO_AXIS_MESH [--" + "|--".join(modes) + "]")
mode = sys.argv[2][2:] if len(sys.argv) == 3 else "default"
rekey = mode in ("rekey", "rekey-nat")
mapping = mode if mode in leases else None
if mapping in ("nested", "recovery"):
    mapping = "pcp"
if mapping:
    # miniupnpd rejects documentation and benchmarking addresses.
    prefix = os.environ.get("LAB_WAN_PREFIX")
    if not prefix:
        raise SystemExit("Set LAB_WAN_PREFIX to the first three octets of an isolated lab /24")
routed = mode in ("routed", "ice", "multi")
remap = mode in ("invite-remap", "invite-private", "remap")
app = Path(sys.argv[1]).resolve(strict=True)
with_member = mode == "member" or (mode == "readdress" and os.getenv("LAB_READDRESS_MODE") == "relay")
ns = {k: f"wm{os.getpid()}{k}" for k in "ahbrs" + ("c" if with_member else "o" if mode == "nested" else "")}


def cmd(*args):
    return sp.check_output(args, text=True, timeout=12).strip()


def inside(n, *args):
    return ("ip", "netns", "exec", ns[n], *args)


def ip(n, *args):
    return cmd("ip", "-n", ns[n], *args)


def pair(a, b, ip1, ip2):
    cmd("ip", "link", "add", a + b, "netns", ns[a], "type", "veth", "peer", b + a, "netns", ns[b])
    for n, name, addr in ((a, a + b, ip1), (b, b + a, ip2)):
        ip(n, "addr", "add", addr + "/24", "dev", name)
        ip(n, "link", "set", name, "up")


def nft(n, *args):
    return cmd(*inside(n, "nft", *args))


def stop(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(6)
        except sp.TimeoutExpired:
            proc.kill()
            proc.wait()
            raise


def launch(n, name, *args):
    with (root / name).open("w") as log:
        proc = sp.Popen(inside(n, *args), stdout=log, stderr=sp.STDOUT)
    stack.callback(stop, proc)
    return proc


def wait(predicate, timeout=15):
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        if predicate():
            return
        time.sleep(0.1)
    for log in root.glob("*.log"):
        if log.name == "stream.log" and "Traceback" not in log.read_text():
            continue
        print(log.name, log.read_text()[-700:])
    raise TimeoutError("WAN checkpoint")


with ExitStack() as stack:
    os.umask(0o077)
    root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
    Path("/run/axis").mkdir(exist_ok=True)
    for node, space in ns.items():
        cmd("ip", "netns", "add", space)
        stack.callback(cmd, "ip", "netns", "del", space)
        ip(node, "link", "set", "lo", "up")
        (root / (node + "-run")).mkdir()
        if node in "rhso":
            cmd(*inside(node, "sysctl", "-qw", "net.ipv4.ip_forward=1"))
    transit = ("172.25.61", "172.25.62") if mode == "invite-private" else ("192.0.2", "198.51.100")
    for i, (node, router, net) in enumerate(zip("ab", "rs", transit), 1):
        # This isolated transit network has no physical device, upstream or internet route.
        if mapping and node == "a":
            net = prefix
        route = routed or (mode == "reflexive" and node == "b")
        lan = f"198.18.{i}" if route and mode not in ("ice", "multi") else f"10.0.{i}"
        pair(node, router, lan+".2", lan+".1")
        pair(router, "h", net + ".2", net + ".1")
        ip(node, "route", "add", "default", "via", lan+".1")
        ip(router, "route", "add", "default", "via", net + ".1")
        nft(router, "add", "table", "ip", "nat")
        # Drop unsolicited packets to the gateway itself as well as forwarded traffic.
        nft(router, "add", "chain", "ip", "nat", "input", "{ type filter hook input priority filter; policy drop; }")
        nft(router, "add", "chain", "ip", "nat", "post", "{ type nat hook postrouting priority srcnat; }")
        if mode in ("v6", "dual"):
            for number, x, y in ((i, node, router), (i+2, router, "h")):
                for end, dev, idx in ((x, x+y, 1), (y, y+x, 2)):
                    ip(end, "-6", "addr", "add", f"2001:db8:{number}::{idx}/64", "dev", dev, "nodad")
            ip(node, "-6", "route", "add", "default", "via", f"2001:db8:{i}::2")
            ip(router, "-6", "route", "add", "default", "via", f"2001:db8:{i+2}::2")
            ip("h", "-6", "route", "add", f"2001:db8:{i}::/64", "via", f"2001:db8:{i+2}::1")
            for fwd in (router, "h"):
                cmd(*inside(fwd, "sysctl", "-qw", "net.ipv6.conf.all.forwarding=1"))
            if mode == "v6":
                ip(node, "-4", "addr", "flush", "dev", node+router)
        if route:
            ip("h", "route", "add", lan+".0/24", "via", net+".2")
            nft(router, "add", "rule", "ip", "nat", "post", "accept")
        if remap:
            # Randomize TCP too. A port-preserving simultaneous open would
            # mask the relay fallback under endpoint-dependent UDP mapping.
            nft(router, "add", "rule", "ip", "nat", "post", "oifname", router + "h",
                "meta", "l4proto", "tcp", "masquerade", "fully-random")
        if remap or ((mapping or mode == "reflexive") and node == "a"):
            # A deterministic endpoint-dependent mapping in the isolated guest.
            nft(router, "add", "rule", "ip", "nat", "post", "oifname", router + "h",
                "ip", "daddr", "{ "+", ".join(x+".1" for x in dict.fromkeys((net, *transit)))+" }",
                "udp", "dport", "42421", "masquerade", "to", ":50001")
            nft(router, "add", "rule", "ip", "nat", "post", "oifname", router + "h",
                "meta", "l4proto", "udp", "masquerade", "to", ":50002")
        nft(router, "add", "rule", "ip", "nat", "post", "oifname", router + "h", "masquerade")
        nft(router, "add", "chain", "ip", "nat", "forward", "{ type filter hook forward priority filter; policy drop; }")
        if mode in ("reverse", "rekey"):
            # Only the member tunnel can open a path to the volunteer.
            # Admission uses its own listener. No extra UDP mappings for
            # disposable lifetime samples in this restricted topology.
            nft(router, "add", "rule", "ip", "nat", "forward", "iifname", router+node,
                "udp", "dport", "42421", "udp", "sport", "!=", "42421", "counter", "drop")
        nft(router, "add", "rule", "ip", "nat", "forward", "iifname", router + node, "accept")
        nft(router, "add", "rule", "ip", "nat", "forward", "ct", "state", "established,related", "accept")
        if route:
            nft(router, "add", "rule", "ip", "nat", "forward", "meta", "l4proto", "udp", "accept")
    if mode in invitations:
        if mode == "invite-private":
            # H signs its primary address. B arrives through the other
            # interface. A reply from that interface's IP is filtered.
            ip("h", "route", "add", "default", "via", transit[0]+".2")
        from invite_nat import exercise
        exercise(app, root, inside, launch, stop, wait, remap, mode in ("invite-hints", "no-udp"), mode == "no-udp")
        sys.exit(0)

    if with_member:
        pair("h", "c", "203.0.113.1", "203.0.113.2")
        ip("c", "route", "add", "default", "via", "203.0.113.1")
    if mode == "readdress":
        from readdress import exercise
        exercise(app, root, inside, launch, stop, wait, ip, nft)
        sys.exit(0)

    from managed import Managed
    mesh = Managed(app, root, inside, launch, wait)
    traffic = Path(__file__).with_name("traffic.py").resolve()
    log = mesh.log
    options = {"a": [], "b": []}
    if mode in ("dual", "v6"):
        ip("h", "-6", "route", "add", "2001:db8::1/128", "dev", "hr")
    if mode == "idle":
        for router in "rs":
            cmd(*inside(router, "sysctl", "-qw", "net.netfilter.nf_conntrack_udp_timeout=9",
                        "net.netfilter.nf_conntrack_udp_timeout_stream=9"))
    if mode == "multi":
        # Interface changes now trigger immediate LAN discovery. Keep the
        # ordinary Mesh listener off these two links so this case can only
        # pass by preserving the other ICE lane after the first goes down.
        for n in "ab":
            nft(n, "add", "table", "ip", "ice_only")
            nft(n, "add", "chain", "ip", "ice_only", "inbound", "{ type filter hook input priority filter; }")
            nft(n, "add", "rule", "ip", "ice_only", "inbound", "iifname", "{ wan1, wan2 }",
                "udp", "dport", "42421", "drop")
        for index in (1, 2):
            dev = f"wan{index}"
            cmd("ip", "link", "add", dev, "netns", ns["a"], "type", "veth", "peer", dev, "netns", ns["b"])
            for n, last in (("a", 1), ("b", 2)):
                ip(n, "addr", "add", f"10.8.{index}.{last}/24", "dev", dev)
                ip(n, "link", "set", dev, "up")
    if mode in ("ice", "multi"):
        for n in "ab":
            options[n] = ["--ice-net", "10.8.0.0/16" if mode == "multi" else "10.0.0.0/16"]
    if mode == "hairpin":
        ip("s", "link", "set", "sb", "netns", ns["r"])
        ip("r", "link", "add", "lan", "type", "bridge")
        for dev in ("ra", "sb"):
            ip("r", "addr", "flush", "dev", dev)
            ip("r", "link", "set", dev, "master", "lan")
            ip("r", "link", "set", dev, "up")
        ip("r", "addr", "add", "10.0.1.1/24", "dev", "lan")
        ip("r", "link", "set", "lan", "up")
        ip("b", "addr", "flush", "dev", "bs")
        ip("b", "addr", "add", "10.0.1.3/24", "dev", "bs")
        ip("b", "route", "replace", "default", "via", "10.0.1.1")
        nft("r", "add", "rule", "ip", "nat", "forward", "iifname", "lan", "accept")
        nft("r", "add", "chain", "ip", "nat", "pre", "{ type nat hook prerouting priority dstnat; }")
        nft("r", "add", "rule", "ip", "nat", "post", "oifname", "lan", "ct", "status", "dnat",
            "snat", "to", "192.0.2.2")
        # Force a hairpin, even though the signed LAN hints are on-link.
        for node, peer in (("a", "3"), ("b", "2")):
            ip(node, "route", "add", "blackhole", "10.0.1."+peer+"/32")
        nft("r", "insert", "rule", "ip", "nat", "post", "oifname", "rh", "ip", "saddr", "10.0.1.3",
            "udp", "dport", "42421", "masquerade", "to", ":50002")

    def chain(family, name, hook):
        nft("h", "add", "chain", family, "paths", name, "{ type filter hook "+hook+" priority filter; }")

    def rule(*args, name="pass", family="ip"):
        nft("h", "add", "rule", family, "paths", name, *args)

    def clear(name="pass", family="ip"):
        nft("h", "flush", "chain", family, "paths", name)

    def counters(family="ip", name="pass"):
        return nft("h", "list", "chain", family, "paths", name)

    nft("h", "add", "table", "ip", "paths")
    chain("ip", "pass", "forward")
    if mode in ("dual", "v6"):
        nft("h", "add", "table", "ip6", "paths")
        chain("ip6", "pass", "forward")
        rule("counter", "drop", family="ip6")
    if mode == "dual":
        nft("s", "add", "rule", "ip", "nat", "input", "udp", "dport", "3478", "accept")
        for i, (n, host, port) in enumerate((
                ("h", "192.0.2.1", "3478"), ("h", "192.0.2.1", "3480"), ("s", "198.51.100.2", "3478"))):
            nft("r", "insert", "rule", "ip", "nat", "post", "oifname", "rh", "ip", "daddr", host,
                "udp", "dport", port, "masquerade", "to", f":{50100+i}")
            launch(n, host+port, sys.executable, traffic.with_name("observer.py"), host, port)
            options["a"].extend(("--stun", host+":"+port))
        options["a"].extend(("--stun", "192.0.2.1:3479"))
        rule("udp", "sport", "3478", "accept")
        rule("udp", "dport", "3478", "accept")

    def delay_from_relay():
        for dev in ("hr", "hs"):
            cmd(*inside("h", "tc", "qdisc", "add", "dev", dev, "root", "netem", "delay", "60ms"))

    if mode == "tcp":
        rule("tcp", "flags", "syn", "counter")
        delay_from_relay()
    else:
        rule("meta", "l4proto", "tcp", "drop")
    # Only inter-peer traffic crosses this hook. The member relay itself
    # needs its authenticated UDP paths throughout the test.
    if mode == "member":
        rule("ip", "saddr", "203.0.113.2", "accept")
        rule("ip", "daddr", "203.0.113.2", "accept")
    if mode not in ("remap", "ice", "multi", "hairpin", "introduce"):
        rule("meta", "l4proto", "udp", "counter", "drop")
    if mode == "diagnostics":
        chain("ip", "observe", "input")
        rule("udp", "length", "40", "drop", name="observe")

    if mapping:
        if mode == "nested":
            ip("h", "link", "set", "hr", "netns", ns["o"])
            ip("o", "link", "set", "hr", "up")
            ip("o", "addr", "replace", prefix+".1/24", "dev", "hr")
            pair("o", "h", "192.0.2.2", "192.0.2.1")
            ip("o", "route", "add", "default", "via", "192.0.2.1")
            nft("o", "add", "table", "ip", "nat")
            nft("o", "add", "chain", "ip", "nat", "post", "{ type nat hook postrouting priority srcnat; }")
            nft("o", "add", "rule", "ip", "nat", "post", "oifname", "oh", "counter", "masquerade")
        else:
            ip("h", "route", "add", "192.0.2.1/32", "dev", "hr")
        nft("r", "add", "rule", "ip", "nat", "input", "iifname", "ra", "accept")
        nft("r", "add", "rule", "ip", "nat", "forward", "ct", "status", "dnat", "accept")
        nft("r", "insert", "rule", "ip", "nat", "forward", "iifname", "ra", "ip", "daddr", "198.51.100.2",
            "ct", "state", "new", "drop")
        if mapping == "auto":
            nft("r", "insert", "rule", "ip", "nat", "input", "udp", "dport", "5351", "drop")
        nft("r", "add", "table", "inet", "filter")
        for hook, kind, priority, target in (("forward", "filter", "filter", "miniupnpd"),
                                             ("prerouting", "nat", "dstnat", "prerouting_miniupnpd"),
                                             ("postrouting", "nat", "srcnat", "postrouting_miniupnpd")):
            nft("r", "add", "chain", "inet", "filter", target)
            nft("r", "add", "chain", "inet", "filter", hook,
                "{ type "+kind+" hook "+hook+" priority "+priority+"; }")
            nft("r", "add", "rule", "inet", "filter", hook, "jump", target)
        config = root/"router.conf"
        config.write_text(f"ext_ifname=rh\next_ip={prefix}.2\nlistening_ip=ra\nenable_upnp=yes\n"
                          "secure_mode=yes\nmin_lifetime=10\n"
                          "allow 1024-65535 10.0.1.2/32 1024-65535\ndeny 0-65535 0.0.0.0/0 0-65535\n")
        launch("r", "router.log", "miniupnpd", "-4", "-N", "-d", "-P", root/"igd.pid", "-f", config,
               *(("-1",) if mapping == "igd1" else ()))
        options["a"] = ["--mapping", "upnp" if mapping == "igd1" else mapping,
                        "--gateway", "10.0.1.1", "--lease", "120" if mode == "recovery" else "12"]

    if mode == "turn":
        import secrets
        password = secrets.token_hex(20)
        credentials = root/"turn.credentials"
        credentials.write_text(f"192.0.2.1 3478 fixture {password}\n")
        chain("ip", "allocations", "input")
        rule("iifname", "!=", "lo", "udp", "dport", "49152-65535", "drop", name="allocations")
        config = root/"turn.conf"
        config.write_text("listening-ip=192.0.2.1\nrelay-ip=192.0.2.1\nrealm=fixture\nlt-cred-mech\n"
                          f"user=fixture:{password}\nno-cli\nno-dtls\nno-tls\nverbose\nno-tcp\nno-tcp-relay\n"
                          f"pidfile={root}/turn.pid\nlog-file=stdout\nuserdb={root}/turn.db\n")
        launch("h", "turn.log", "turnserver", "-c", config)
        for n in "ab":
            options[n] = ["--ice-net", "192.0.2.1/32", "--turn-file", credentials]

    mesh.run("h", "create", root/"net", data="fixture\n")
    relay = mesh.tunnel("h", "connect", *(("--share-relay",) if mode not in ("member", "introduce") else ()))
    wait(lambda: "Signed peer routes ready" in log("h"))
    if mode == "member":
        mesh.enroll("c", "h", "--share-relay")
    if mode == "reverse" or rekey:
        # The volunteer listens only inside its signed tunnel. Verify both
        # outbound TCP streams there, with no A-B transit.
        chain("ip", "inbound", "input")
        rule("iifname", "axis0", "tcp", "dport", "42421", "tcp", "flags", "syn", "counter", name="inbound")
    a = mesh.enroll("a", "h", *options["a"])
    b = mesh.enroll("b", "h", *options["b"])
    ips = {n: mesh.address(n) for n in "ab"}
    peers = {"a": ips["b"], "b": ips["a"]}

    def both(message):
        return all(message in log(n) for n in "ab")

    def latest(n):
        # An "unreachable: no verified direct path or connected relay"
        # diagnostic contains both words but is not a selected path.
        return next((row for row in reversed(log(n).splitlines())
                     if row.startswith(peers[n]+" ") and (row.endswith(" direct") or
                         row in (peers[n]+" relay", peers[n]+" waiting"))), "")

    def state(path):
        return all(path in latest(n) for n in "ab")

    def sessions():
        return [mesh.handshakes(n)[peers[n]] for n in "ab"]

    stamps = None

    def progress(label):
        before = len(log("stream").splitlines())
        wait(lambda: len(log("stream").splitlines()) >= before+12, 6)
        assert client.poll() is None and server.poll() is None
        if stamps:
            assert sessions() == stamps, label
        print(label, "TCP stable", flush=True)

    wait(lambda: all(peers[n]+" authenticated pair ready" in log(n) for n in "ab"), 30)
    server = launch("b", "server.log", sys.executable, traffic, "server", ips["a"], ips["b"])
    wait(lambda: "ready" in log("server"))
    client = launch("a", "stream.log", sys.executable, traffic, "client", ips["a"], ips["b"],
                    *(("--rekey",) if rekey else ()))
    progress("Joined by invitation")
    stamps = sessions()
    if mode == "introduce":
        # Only H could see both public endpoints. No discovery service and no
        # volunteer. Even after H leaves, the original stream must keep moving.
        assert state("IPv4")
        assert not any("member relay received ciphertext" in log(n) for n in "ab")
        stop(relay)
        progress("Direct after the introducing member left")
        # Neither roster contains the other gateway's NAT address. After
        # both processes stop, only freshly re-proved saved tuples can work.
        stop(client)
        stop(server)
        stop(a)
        stop(b)
        for n in "ab":
            assert (root/n/"last-paths").stat().st_mode & 0o077 == 0
            mesh.tunnel(n, "connect")
        wait(lambda: all(peers[n]+" authenticated pair ready" in log(n) for n in "ab"))
        assert state("IPv4")
        for n in "ab":
            cmd(*inside(n, "ping", "-q", "-n", "-c3", "-i.2", "-W1", peers[n]))
        print("Revalidated remembered NAT addresses after both endpoints restarted")
        sys.exit(0)
    if mode == "tcp":
        wait(lambda: state("TCP direct"))
        syn = next(row for row in counters().splitlines() if "tcp flags" in row)
        assert int(syn.split("packets ")[1].split()[0]) >= 2
        stop(relay)
        time.sleep(3)
        progress("Simultaneous open without relay")
        sys.exit(0)
    if rekey or mode in ("reverse", "member", "remap"):
        wait(lambda: both("member relay received ciphertext"))
        assert not any("direct" in latest(n) for n in "ab")
        progress("Member relay")
        if mode == "member":
            assert both(mesh.address("c")+" IPv4")
            stop(relay)
            time.sleep(2)
            progress("Volunteer relay after creator shutdown")
        if mode == "reverse" or rekey:
            assert int(counters(name="inbound").split("packets ")[1].split()[0]) >= 2
            progress("Outbound TCP inside member tunnels")
        if rekey:
            if mode == "rekey-nat":
                # Let the two probes cross in flight before the idle samples
                # slow down the clients. The volunteer keeps probing normally.
                delay_from_relay()
            # Span both E047 rekey (120 s) and key expiration (180 s).
            until = time.monotonic() + 185
            while time.monotonic() < until:
                time.sleep(1)
                assert client.poll() is None, log("stream")[-300:]
                assert not any(row.endswith((" waiting", " relay")) for row in log("h").splitlines()), log("h")
                assert all(log(n).count("Member seed connected") == 1 for n in "ab")
            if mode == "rekey-nat":
                assert both("Idle UDP survived 15 s, keepalive 7500 ms")
            renewed = sessions()
            assert all(new > old for old, new in zip(stamps, renewed))
            stamps = renewed
            progress("Relay past key expiry")
        if mode == "remap":
            wait(lambda: both("outbound and return confirmed"))
            time.sleep(6)
            assert not any("direct" in latest(n) for n in "ab")
            progress("Destination-dependent mappings")
        sys.exit(0)

    def allow_direct(family="ip"):
        clear(family=family)
        rule("meta", "l4proto", "tcp", "drop", family=family)
        rule("udp", "length", ">", "512", "counter", family=family)

    if mode in ("ice", "multi", "turn"):
        wait(lambda: both("ICE received ciphertext"), 25)
        progress("ICE")
        if mode == "turn":
            assert both("relay to relay")
            allow_direct()
            wait(lambda: state("IPv4") and both("ICE released"))
            progress("TURN to direct")
            wait(lambda: log("turn").count("lifetime=0") >= 2)
            sys.exit(0)
        if mode == "multi":
            first = next(line.split()[-1] for line in log("a").splitlines() if "ICE selected" in line)
            assert first in ("wan1", "wan2")
            other = "wan2" if first == "wan1" else "wan1"
            ip("a", "link", "set", first, "down")
            wait(lambda: all(any("ICE received ciphertext host to "+kind+" via "+other in log(n)
                                 for kind in ("host", "prflx")) for n in "ab"), 25)
            progress("ICE alternate interface")
        stop(relay)
        time.sleep(2)
        progress("ICE without relay")
        sys.exit(0)

    if mode in ("dual", "v6"):
        if mode == "dual":
            allow_direct()
            wait(lambda: state("IPv4"), 30)
            progress("IPv6 stalled, IPv4")
            wait(lambda: "STUN 3 responses, 1 missing, 3 distinct mappings, address changed, port changed" in log("a"))
            rule("drop")
        allow_direct("ip6")
        wait(lambda: state("IPv6"), 30)
        progress("IPv6")
        assert "packets 0 " not in counters("ip6")
        if mode == "dual":
            rule("drop", family="ip6")
            allow_direct()
            wait(lambda: state("IPv4"), 30)
            progress("IPv4 restored")
        sys.exit(0)

    if mode == "diagnostics":
        wait(lambda: both("outbound unseen, return unknown"))
        chain("ip", "responses", "output")
        rule("udp", "length", "40", "drop", name="responses")
        clear("observe")
        wait(lambda: both("outbound seen, return unconfirmed"))
        progress("UDP return blocked")
        clear("responses")
        wait(lambda: both("outbound and return confirmed, another port: no reply observed"))
        for i, router in enumerate("rs", 1):
            nft(router, "add", "chain", "ip", "nat", "pre", "{ type nat hook prerouting priority dstnat; }")
            nft(router, "add", "rule", "ip", "nat", "pre", "udp", "sport", "!=", "42421",
                "udp", "dport", "42421", "dnat", "to", f"10.0.{i}.2")
            nft(router, "add", "rule", "ip", "nat", "forward", "ct", "status", "dnat", "accept")
        wait(lambda: both("another port: confirmed"))
        progress("Alternate source port allowed")

    if mode == "hairpin":
        for last, port in ((2, "42421"), (3, "50002")):
            nft("r", "add", "rule", "ip", "nat", "pre", "ip", "daddr", "192.0.2.2",
                "udp", "dport", port, "dnat", "to", f"10.0.1.{last}:42421")
        wait(lambda: state("IPv4") and both("verified shared external address"))
        stop(relay)
        for last in (2, 3):
            nft("r", "insert", "rule", "ip", "nat", "forward", "iifname", "lan", "oifname", "lan",
                "ct", "status", "dnat", "ip", "daddr", f"10.0.1.{last}", "udp", "length", ">", "512", "counter")
        time.sleep(2)
        progress("Gateway hairpin with relay offline")
        rules = nft("r", "list", "chain", "ip", "nat", "forward")
        assert rules.count("counter packets") == 2 and "packets 0 " not in rules, rules
        sys.exit(0)

    if mode == "default":
        assert both("member relay received ciphertext")
        probe = launch("a", "ping.log", "ping", "-n", "-i", "0.1", ips["b"])
        before = len(log("stream").splitlines())
    allow_direct()
    if mode == "reflexive":
        for port in ("50001", "50002"):
            rule("udp", "sport", port, "udp", "length", ">", "512", "counter")
    if mapping:
        def mapped():
            return "dnat" in nft("r", "list", "chain", "inet", "filter", "prerouting_miniupnpd")

        if mode == "nested":
            wait(lambda: "Possible upstream NAT" in log("a"))
            time.sleep(5)
            assert mapped() and "mapped" not in log("b") and not state("direct")
            assert "packets 0 " not in nft("o", "list", "chain", "ip", "nat", "post")
            progress("Inner-only mapping rejected")
            sys.exit(0)
        wait(lambda: "mapped direct" in latest("b"), 25)
        assert mapped()
        if mapping in ("upnp", "igd1"):
            version = "1" if mapping == "igd1" else "2"
            assert "IGD WANIPConnection v"+version in log("a")
        if mapping == "auto":
            events = log("a")
            assert events.index("pcp mapping unavailable") < events.index("pmp mapping unavailable") < events.index("upnp lease obtained")
        progress(mapping)
        if mode == "recovery":
            nft("r", "flush", "chain", "inet", "filter", "prerouting_miniupnpd")
            cmd(*inside("r", "conntrack", "-D", "-p", "udp", "-s", "198.51.100.2"))
            wait(lambda: "mapped path withdrawn" in log("b"), 20)
            wait(lambda: "Refreshing lease" in log("a"))
            wait(lambda: state("direct") and "mapped direct" in log("b").split("mapped path withdrawn")[-1]
                 and mapped(), 20)
            progress("Withdrawal and revalidation")
        elif mapping == "pcp":
            wait(lambda: log("a").count("pcp lease obtained") >= 2)
            progress("PCP renewal")
        stop(client)
        stop(a)
        assert not mapped()
        print("Lease removed")
        sys.exit(0)
    wait(lambda: state("IPv4"), 30)
    progress("Direct")
    assert "packets 0 " not in counters().split("counter", 1)[1].splitlines()[0]
    if mode == "default":
        import signal
        from itertools import pairwise
        probe.send_signal(signal.SIGINT)
        assert probe.wait(timeout=3) == 0
        print(next(row for row in log("ping").splitlines() if "packet loss" in row))
        samples = list(map(int, log("stream").splitlines()[before-1:]))
        print("Relay to direct max gap ms", round(max(y-x for x, y in pairwise(samples))/1e6, 2))
    if mode == "reflexive":
        assert peers["b"]+" verified peer-reflexive port" in log("b")
        for port in ("50001", "50002"):
            row = next(line for line in counters().splitlines() if port in line)
            assert ("packets 0 " in row) == (port == "50001"), row
    if mode == "idle":
        import signal
        wait(lambda: both("Idle UDP survived 5"))
        client.send_signal(signal.SIGSTOP)
        try:
            time.sleep(6.5)
        finally:
            client.send_signal(signal.SIGCONT)
        progress("After idle interval")
        wait(lambda: both("Idle UDP 15 s return not seen"), 25)
        progress("9 s timeout, 5 s survived and 15 s missed")
        sys.exit(0)
    if mode == "roam":
        ip("r", "address", "del", "192.0.2.2/24", "dev", "rh")
        ip("r", "address", "add", "192.0.2.3/24", "dev", "rh")
        ip("r", "route", "replace", "default", "via", "192.0.2.1")
        wait(lambda: peers["b"]+" verified endpoint change" in log("b") and state("IPv4"), 30)
        progress("New gateway address")
        sys.exit(0)
    rule("counter", "drop")
    wait(lambda: state("relay"))
    progress("Relay")
    clear()
    wait(lambda: state("IPv4"), 30)
    progress("Direct recovery")
    stop(relay)
    time.sleep(4)
    progress("Relay offline")
    relay = mesh.tunnel("h", "connect", "--share-relay")
    wait(lambda: all(log(n).count("Member seed connected") >= 2 for n in "ab"), 30)
    progress("Relay back")
