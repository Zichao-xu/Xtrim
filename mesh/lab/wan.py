"""Two NATs, an isolated transit router and a self-hosted relay."""

import os
from sessions import session_stamps
import subprocess as sp
import sys
import tempfile
import time
from contextlib import ExitStack
from itertools import pairwise
from pathlib import Path

remap = sys.argv[2:] == ["--remap"]
reflexive = sys.argv[2:] == ["--reflexive"]
extra = sys.argv[2:]
rekey = extra == ["--rekey"]
reverse = extra == ["--reverse"] or rekey
nested = extra == ["--nested"]
recovery = extra == ["--recovery"]
multi = extra == ["--multi"]
hairpin = extra == ["--hairpin"]
idle = extra == ["--idle"]
member = extra == ["--member"]
derp = extra == ["--derp"]
turn = extra == ["--turn"]
ice = extra == ["--ice"] or turn or multi
routed = extra == ["--routed"] or (ice and not turn)
roam = extra == ["--roam"]
diagnostic = extra == ["--diagnostics"]
tcp = extra == ["--tcp"]
dual = extra == ["--dual"]
v6 = extra == ["--v6"]
mapping = (
    extra[0][2:]
    if extra in (["--pcp"], ["--pmp"], ["--upnp"], ["--igd1"], ["--auto"])
    else None
)
if nested or recovery:
    mapping = "pcp"
if not __debug__ or (
    len(sys.argv) != 2
    and not (
        reverse
        or hairpin
        or idle
        or derp
        or member
        or ice
        or roam
        or routed
        or diagnostic
        or tcp
        or remap
        or reflexive
        or dual
        or v6
        or mapping
    )
):
    raise SystemExit("Run as root with the path to the extracted mesh command")
app = Path(sys.argv[1]).resolve(strict=True)
ref_nodes = os.getenv("AXIS_MESH_REF_NODES", "")
reference = Path(os.environ["AXIS_MESH_REFERENCE"]).resolve(strict=True) if ref_nodes else app
coordinator = reference if "h" in ref_nodes else app
traffic = Path(__file__).with_name("traffic.py").resolve()
ns = {
    k: f"wm{os.getpid()}{k}"
    for k in ("ahbrscw" if member else "ahbrso" if nested else "ahbrs")
}


def cmd(*args):
    return sp.check_output(args, text=True, timeout=12).strip()


def inside(n, *args):
    return ("ip", "netns", "exec", ns[n], *args)


def ip(n, *args):
    return cmd("ip", "-n", ns[n], *args)


def pair(a, b, ip1, ip2):
    cmd(
        "ip",
        "link",
        "add",
        a + b,
        "netns",
        ns[a],
        "type",
        "veth",
        "peer",
        b + a,
        "netns",
        ns[b],
    )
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


def start(n, restore=False):
    return launch(
        n,
        n + ".log",
        "unshare",
        "--mount",
        "--propagation",
        "private",
        "sh",
        "-ec",
        'mount --bind "$1" /run/axis; shift; exec "$@"',
        "mesh",
        root / (n + "-run"),
        *((os.environ["DERP_CLIENT"], "mesh") if derp and n != "h" else (reference if n in ref_nodes else app,)),
        "--home",
        root / n,
        "hub" if n == "h" else "join",
        *(() if restore else (bundle,)),
        *(
            ("--ice-net", "10.8.0.0/16" if multi else "10.0.0.0/16")
            if ice and not turn and n != "h"
            else ()
        ),
        *(
            ("--ice-net", "192.0.2.1/32", "--turn-file", root / "turn.credentials")
            if turn and n != "h"
            else ()
        ),
        *(("--check-udp",) if diagnostic or idle or hairpin or mapping else ()),
        *(("--idle-test",) if idle and n != "h" else ()),
        *(("--filter-ip", "198.51.100.1") if diagnostic and n == "h" else ()),
        *(("--via-member", "10.77.0.3") if member and n in "ab" else ()),
        *(("--share-relay",) if member and n == "c" else ()),
        *(("--derp", "https://192.0.2.1:8443") if derp and n != "h" else ()),
        *(("--relay-only",) if reverse and n != "h" else ()),
        *(("--tcp",) if tcp and n != "h" else ()),
        *(
            (
                "--mapping",
                "upnp" if mapping == "igd1" else mapping,
                "--gateway", "10.0.1.1",
                "--lease",
                "120" if recovery else "12",
            )
            if n == "a" and mapping
            else ()
        ),
        *(
            (
                "--stun",
                "192.0.2.1:3478",
                "--stun",
                "198.51.100.2:3478",
                "--stun",
                "192.0.2.1:3480",
                "--stun",
                "192.0.2.1:3479",
            )
            if n == "a" and dual
            else ()
        ),
    )


def wait(predicate, timeout=15):
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        if predicate():
            return
        time.sleep(0.1)
    for log in root.glob("*.log"):
        print(log.name, log.read_text()[-700:])
    raise TimeoutError("WAN checkpoint")


def state(mode):
    return all(latest(n).endswith(" " + mode) for n in "ab")


def latest(n):
    lines = (root / (n + ".log")).read_text().splitlines()
    return next(
        (
            row
            for row in reversed(lines)
            if row.endswith((" direct", " relay", " waiting"))
        ),
        "",
    )


def mesh_port(n):
    rows = cmd(*inside(n, "ss", "-H", "-u", "-a", "-n", "-p")).splitlines()
    ports = [row.split()[3].split(":")[-1] for row in rows
             if app.name in row and row.split()[3].startswith("0.0.0.0:")
             and row.split()[3] != "0.0.0.0:42100"]
    assert len(ports) == 1, rows
    return ports[0]


def progress(label):
    before = len(stream.read_text().splitlines())
    wait(lambda: len(stream.read_text().splitlines()) >= before + 12, 5)
    assert client.poll() is None and server.poll() is None
    if label != "UDP blocked at startup":
        current = session_stamps(root)
        assert stamps == current, (label, stamps, current)
    print(label, "TCP stable", flush=True)


with ExitStack() as stack:
    os.umask(0o077)
    root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
    Path("/run/axis").mkdir(exist_ok=True)
    for node, space in ns.items():
        cmd("ip", "netns", "add", space)
        stack.callback(cmd, "ip", "netns", "del", space)
        ip(node, "link", "set", "lo", "up")
        (root / (node + "-run")).mkdir()
        if node in "rhswo":
            cmd(*inside(node, "sysctl", "-qw", "net.ipv4.ip_forward=1"))
    for i, (node, router, net) in enumerate(
        [("a", "r", "192.0.2"), ("b", "s", "198.51.100")]
        + ([("c", "w", "203.0.113")] if member else []),
        1,
    ):
        # miniupnpd refuses documentation prefixes. This isolated transit
        # network has no physical device, upstream or internet route.
        if mapping and node == "a":
            net = "11.22.33"
        pair(node, router, f"10.0.{i}.2", f"10.0.{i}.1")
        pair(router, "h", net + ".2", net + ".1")
        ip(node, "route", "add", "default", "via", f"10.0.{i}.1")
        ip(router, "route", "add", "default", "via", net + ".1")
        nft(router, "add", "table", "ip", "nat")
        # Drop unsolicited packets to the gateway itself as well as forwarded traffic.
        nft(
            router,
            "add",
            "chain",
            "ip",
            "nat",
            "input",
            "{ type filter hook input priority filter; policy drop; }",
        )
        nft(
            router,
            "add",
            "chain",
            "ip",
            "nat",
            "post",
            "{ type nat hook postrouting priority srcnat; }",
        )
        if dual or v6:
            for number, x, y in ((i, node, router), (i + 2, router, "h")):
                for end, dev, idx in ((x, x + y, 1), (y, y + x, 2)):
                    ip(
                        end,
                        "-6",
                        "addr",
                        "add",
                        f"2001:db8:{number}::{idx}/64",
                        "dev",
                        dev,
                        "nodad",
                    )
            ip(node, "-6", "route", "add", "default", "via", f"2001:db8:{i}::2")
            ip(router, "-6", "route", "add", "default", "via", f"2001:db8:{i + 2}::2")
            ip(
                "h",
                "-6",
                "route",
                "add",
                f"2001:db8:{i}::/64",
                "via",
                f"2001:db8:{i + 2}::1",
            )
            for forwarder in (router, "h"):
                cmd(
                    *inside(
                        forwarder, "sysctl", "-qw", "net.ipv6.conf.all.forwarding=1"
                    )
                )
            if v6:
                ip(
                    node,
                    "addr",
                    "flush",
                    "dev",
                    node + router,
                    "scope",
                    "global",
                    "to",
                    "0.0.0.0/0",
                )
        if routed or (reflexive and node == "b"):
            # A routed listener can receive a first datagram from a port
            # that differs from the one observed by the hub.
            ip("h", "route", "add", f"10.0.{i}.0/24", "via", net + ".2")
            nft(router, "add", "rule", "ip", "nat", "post", "accept")
        if remap or ((reflexive or mapping) and node == "a"):
            # A deterministic endpoint-dependent mapping in the isolated guest.
            nft(
                router,
                "add",
                "rule",
                "ip",
                "nat",
                "post",
                "oifname",
                router + "h",
                "udp",
                "dport",
                "42421",
                "masquerade",
                "to",
                ":50001",
            )
            nft(
                router,
                "add",
                "rule",
                "ip",
                "nat",
                "post",
                "oifname",
                router + "h",
                "meta",
                "l4proto",
                "udp",
                "masquerade",
                *(("to", ":50002") if not mapping else ()),
            )
        nft(
            router,
            "add",
            "rule",
            "ip",
            "nat",
            "post",
            "oifname",
            router + "h",
            "masquerade",
        )
        nft(
            router,
            "add",
            "chain",
            "ip",
            "nat",
            "forward",
            "{ type filter hook forward priority filter; policy drop; }",
        )
        nft(
            router,
            "add",
            "rule",
            "ip",
            "nat",
            "forward",
            "iifname",
            router + node,
            "accept",
        )
        nft(
            router,
            "add",
            "rule",
            "ip",
            "nat",
            "forward",
            "ct",
            "state",
            "established,related",
            "accept",
        )
        if routed or (reflexive and node == "b"):
            nft(
                router,
                "add",
                "rule",
                "ip",
                "nat",
                "forward",
                "meta",
                "l4proto",
                "udp",
                "accept",
            )
        (root / (node + ".json")).write_text(
            cmd(app, "--home", root / node, "init", f"10.77.0.{i}")
        )
    if idle:
        for router in "rs":
            cmd(
                *inside(
                    router,
                    "sysctl",
                    "-qw",
                    "net.netfilter.nf_conntrack_udp_timeout=9",
                    "net.netfilter.nf_conntrack_udp_timeout_stream=9",
                )
            )
    if multi:
        for index in (1, 2):
            dev = f"wan{index}"
            cmd(
                "ip",
                "link",
                "add",
                dev,
                "netns",
                ns["a"],
                "type",
                "veth",
                "peer",
                dev,
                "netns",
                ns["b"],
            )
            for n, last in (("a", 1), ("b", 2)):
                ip(n, "addr", "add", f"10.8.{index}.{last}/24", "dev", dev)
                ip(n, "link", "set", dev, "up")
    if hairpin:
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
        nft(
            "r",
            "add",
            "chain",
            "ip",
            "nat",
            "pre",
            "{ type nat hook prerouting priority dstnat; }",
        )
        nft(
            "r",
            "add",
            "rule",
            "ip",
            "nat",
            "post",
            "oifname",
            "lan",
            "ct",
            "status",
            "dnat",
            "snat",
            "to",
            "192.0.2.2",
        )
    nft("h", "add", "table", "ip", "paths")
    nft(
        "h",
        "add",
        "chain",
        "ip",
        "paths",
        "pass",
        "{ type filter hook forward priority filter; }",
    )
    nft(
        "h",
        "add",
        "rule",
        "ip",
        "paths",
        "pass",
        "udp",
        "length",
        ">",
        "512",
        "counter",
    )
    if reflexive:
        for port in ("50001", "50002"):
            nft(
                "h",
                "add",
                "rule",
                "ip",
                "paths",
                "pass",
                "udp",
                "sport",
                port,
                "udp",
                "length",
                ">",
                "512",
                "counter",
            )
    if tcp:
        for dev in ("hr", "hs"):
            cmd(
                *inside(
                    "h",
                    "tc",
                    "qdisc",
                    "add",
                    "dev",
                    dev,
                    "root",
                    "netem",
                    "delay",
                    "60ms",
                )
            )
        nft("h", "add", "rule", "ip", "paths", "pass", "tcp", "flags", "syn", "counter")
    if dual or v6:
        nft("h", "add", "table", "ip6", "paths")
        for chain, hook in (("pass", "forward"), ("local", "input")):
            nft(
                "h",
                "add",
                "chain",
                "ip6",
                "paths",
                chain,
                "{ type filter hook " + hook + " priority filter; }",
            )
        nft(
            "h",
            "add",
            "rule",
            "ip6",
            "paths",
            "local",
            "udp",
            "dport",
            "42421",
            "counter",
            "drop",
        )
        nft(
            "h",
            "add",
            "rule",
            "ip6",
            "paths",
            "pass",
            "udp",
            "length",
            ">",
            "512",
            "counter",
        )
    if dual:
        nft("s", "add", "rule", "ip", "nat", "input", "udp", "dport", "3478", "accept")
        for i, (n, host, port) in enumerate(
            [
                ("h", "192.0.2.1", "3478"),
                ("h", "192.0.2.1", "3480"),
                ("s", "198.51.100.2", "3478"),
            ]
        ):
            nft(
                "r",
                "insert",
                "rule",
                "ip",
                "nat",
                "post",
                "oifname",
                "rh",
                "ip",
                "daddr",
                host,
                "udp",
                "dport",
                port,
                "masquerade",
                "to",
                f":{50100 + i}",
            )
            launch(
                n,
                host + port,
                sys.executable,
                traffic.with_name("observer.py"),
                host,
                port,
            )
    if mapping:
        prefix = Path(os.environ["UPNP_ROOT"])
        cmd(*inside("r", "sh", prefix / "etc/miniupnpd/nft_init.sh"))
        nft("r", "add", "rule", "inet", "filter", "forward", "accept")
        nft("r", "add", "rule", "ip", "nat", "input", "iifname", "ra", "accept")
        nft(
            "r", "add", "rule", "ip", "nat", "forward", "ct", "status", "dnat", "accept"
        )
        # A can only reach B through an inbound lease. Stop A from first
        # creating an unrelated outbound mapping for the same tuple.
        nft(
            "r",
            "insert",
            "rule",
            "ip",
            "nat",
            "forward",
            "iifname",
            "ra",
            "ip",
            "daddr",
            "198.51.100.2",
            "ct",
            "state",
            "new",
            "drop",
        )
        if mapping == "auto":
            nft(
                "r",
                "insert",
                "rule",
                "ip",
                "nat",
                "input",
                "udp",
                "dport",
                "5351",
                "drop",
            )
        config = root / "router.conf"
        config.write_text(
            "ext_ifname=rh\next_ip=11.22.33.2\nlistening_ip=ra\nenable_upnp=yes\nenable_pcp_pmp=yes\nsecure_mode=yes\nmin_lifetime=10\nallow 1024-65535 10.0.1.2/32 1024-65535\ndeny 0-65535 0.0.0.0/0 0-65535\n"
        )
        launch(
            "r",
            "router.log",
            prefix / "usr/sbin/miniupnpd",
            "-4",
            "-d",
            "-P",
            root / "igd.pid",
            "-f",
            config,
            *(("-1",) if mapping == "igd1" else ()),
        )
    if turn or derp:
        import json
        import secrets

        cert = root / "cert.pem"
        key = root / "key.pem"
        password = secrets.token_hex(20)
        cmd(
            "openssl",
            "req",
            "-x509",
            "-newkey",
            "ec",
            "-pkeyopt",
            "ec_paramgen_curve:P-256",
            "-nodes",
            "-subj",
            "/CN=fixture",
            "-addext",
            "subjectAltName=IP:192.0.2.1",
            "-keyout",
            key,
            "-out",
            cert,
        )
        os.environ["SSL_CERT_FILE"] = str(cert)
    if derp:
        relay_server = launch("h", "derp.out", os.environ["DERP_FIXTURE"], cert, key)
    if turn:
        (root / "turn.credentials").write_text(f"192.0.2.1 3478 fixture {password}\n")
        # Only TURN control is reachable from clients. Relayed packets
        # stay on the server. Host-to-relay checks cannot win this test.
        nft("h", "add", "table", "ip", "allocations")
        nft("h", "add", "chain", "ip", "allocations", "input",
            "{ type filter hook input priority filter; policy accept; }")
        nft("h", "add", "rule", "ip", "allocations", "input", "iifname", "!=", "lo",
            "udp", "dport", "49152-65535", "drop")
        config = root / "turn.conf"
        config.write_text(
            f"listening-ip=192.0.2.1\nrelay-ip=192.0.2.1\nrealm=fixture\nlt-cred-mech\nuser=fixture:{password}\ncert={cert}\npkey={key}\nno-cli\nno-dtls\nno-tls\nverbose\nno-tcp\nno-tcp-relay\npidfile={root}/turn.pid\nlog-file=stdout\nuserdb={root}/turn.db\n"
        )
        launch("h", "turn.out", os.environ["TURNSERVER"], "-c", config)
    pub = root / "hub.pem"
    server = (
        "2001:db8:3::2" if v6 else "192.0.2.1,2001:db8:3::2" if dual else "192.0.2.1"
    )
    if nested:
        ip("h", "link", "set", "hr", "netns", ns["o"])
        ip("o", "link", "set", "hr", "up")
        ip("o", "addr", "replace", "11.22.33.1/24", "dev", "hr")
        pair("o", "h", "192.0.2.2", "192.0.2.1")
        ip("o", "route", "add", "default", "via", "192.0.2.1")
        nft("o", "add", "table", "ip", "nat")
        nft(
            "o",
            "add",
            "chain",
            "ip",
            "nat",
            "post",
            "{ type nat hook postrouting priority srcnat; }",
        )
        nft(
            "o",
            "add",
            "rule",
            "ip",
            "nat",
            "post",
            "oifname",
            "oh",
            "counter",
            "masquerade",
        )
    elif mapping:
        server = "11.22.33.1"
    pub.write_text(cmd(coordinator, "--home", root / "h", "hub-init", server) + "\n")
    bundle = root / "network"
    cmd(
        coordinator,
        "--home",
        root / "admin",
        "sign",
        bundle,
        root / "a.json",
        root / "b.json",
        *((root / "c.json",) if member else ()),
        "--hub",
        pub,
    )
    hub = start("h")
    wait(lambda: "ready" in (root / "h.log").read_text())
    # Prevent UDP mapping as well as peer traffic until the TCP relay has carried data.
    nft(
        "h",
        "add",
        "chain",
        "ip",
        "paths",
        "local",
        "{ type filter hook input priority filter; }",
    )
    nft(
        "h",
        "add",
        "rule",
        "ip",
        "paths",
        "local",
        "udp",
        "dport",
        "42421",
        "counter",
        "drop",
    )
    started = time.monotonic()
    a = start("a")
    b = start("b")
    wait(lambda: state("direct" if tcp else "relay"))
    if turn:
        assert "ALLOCATE processed, success" not in (root / "turn.out").read_text()
    server = launch("b", "server.log", sys.executable, traffic, "server")
    wait(lambda: "ready" in (root / "server.log").read_text())
    stream = root / "stream"
    client = launch("a", "stream", sys.executable, traffic, "client", *(["--rekey"] if rekey else []))
    progress("UDP blocked at startup")
    stamps = session_stamps(root)
    if os.getenv("AXIS_MESH_PROFILE"):
        print("Launch to 12 TCP echoes (ms)", round(1000 * (time.monotonic() - started)))
        for name, proc in (("hub", hub), ("node A", a), ("node B", b)):
            base = Path("/proc") / str(proc.pid)
            children = (base / "task" / str(proc.pid) / "children").read_text().split()
            for pid in [str(proc.pid), *children]:
                status = (Path("/proc") / pid / "status").read_text().splitlines()
                print(name, *(s for s in status if s.startswith(("Name:", "VmRSS:", "VmHWM:"))))
    if reverse:
        assert "packets 0 " in nft("h", "list", "chain", "ip", "paths", "local")
        nft("h", "flush", "chain", "ip", "paths", "local")
        time.sleep(2)
        assert state("relay")
        progress("Outbound TCP only")
        if rekey:
            # Exceed both the 120 s rekey and the 180 s hard key lifetime.
            time.sleep(185)
            renewed = session_stamps(root)
            assert all(new > old for old, new in zip(stamps, renewed))
            stamps = renewed
            progress("Relay past key expiry")
            for name in ("a.log", "b.log"):
                log = (root / name).read_text()
                assert log.count("Hub connected") == 1 and "retrying" not in log, log
        stop(client)
        sys.exit(0)
    if hairpin:
        for n, last in (("a", 2), ("b", 3)):
            nft(
                "r",
                "add",
                "rule",
                "ip",
                "nat",
                "pre",
                "ip",
                "daddr",
                "192.0.2.2",
                "udp",
                "dport",
                mesh_port(n),
                "counter",
                "dnat",
                "to",
                f"10.0.1.{last}",
            )
        nft("h", "flush", "chain", "ip", "paths", "local")
        wait(lambda: state("direct"))
        wait(
            lambda: all(
                "verified shared external address" in (root / (n + ".log")).read_text()
                for n in "ab"
            )
        )
        stop(hub)
        # NAT chains count only the packet that creates the binding.
        # Count both translated directions in the forwarding hook instead.
        for last in (2, 3):
            nft("r", "insert", "rule", "ip", "nat", "forward",
                "iifname", "lan", "oifname", "lan", "ct", "status", "dnat",
                "ip", "daddr", f"10.0.1.{last}", "meta", "l4proto", "udp", "counter")
        time.sleep(2)
        progress("Gateway hairpin with hub offline")
        rules = nft("r", "list", "chain", "ip", "nat", "forward")
        assert rules.count("counter packets") == 2 and "packets 0 " not in rules, rules
        stop(client)
        sys.exit(0)
    if member:
        for src, dst in [("192.0.2.2", "198.51.100.2"), ("198.51.100.2", "192.0.2.2")]:
            nft(
                "h",
                "add",
                "rule",
                "ip",
                "paths",
                "pass",
                "ip",
                "saddr",
                src,
                "ip",
                "daddr",
                dst,
                "drop",
            )
        c = start("c")
        nft("h", "flush", "chain", "ip", "paths", "local")
        wait(
            lambda: all(
                "10.77.0.3 IPv4" in (root / (n + ".log")).read_text() for n in "ab"
            )
        )
        stop(hub)
        time.sleep(2)
        progress("Member relay after hub shutdown")
        wait(
            lambda: all(
                "member relay received" in (root / (n + ".log")).read_text()
                for n in "ab"
            )
        )
        stop(client)
        sys.exit(0)
    if derp:
        wait(
            lambda: all(
                "DERP path verified" in (root / (n + ".log")).read_text() for n in "ab"
            ),
            25,
        )
        stop(relay_server)
        wait(lambda: all("DERP disconnected" in (root / (n + ".log")).read_text() for n in "ab"))
        progress("DERP outage with hub available")
        launch("h", "derp-restart.out", os.environ["DERP_FIXTURE"], cert, key)
        wait(lambda: all((root / (n + ".log")).read_text().count("DERP path verified") >= 2 for n in "ab"), 30)
        stop(hub)
        time.sleep(2)
        progress("DERP with UDP blocked and hub offline")
        stop(client)
        sys.exit(0)
    if tcp:
        assert all("TCP direct" in latest(n) for n in "ab")
        rule = next(
            row.strip()
            for row in nft("h", "list", "chain", "ip", "paths", "pass").splitlines()
            if "tcp flags" in row
        )
        assert int(rule.split("packets ")[1].split()[0]) >= 2
        print(rule, flush=True)
        stop(hub)
        time.sleep(3)
        progress("TCP simultaneous open without hub")
        stop(client)
        sys.exit(0)
    if dual or v6:
        wait(
            lambda: (
                "packets 0 " not in nft("h", "list", "chain", "ip6", "paths", "local")
            ),
            5,
        )
    else:
        assert "packets 0 " not in nft("h", "list", "chain", "ip", "paths", "local")
    if ice:
        wait(
            lambda: all(
                "ICE received ciphertext" in (root / (n + ".log")).read_text()
                for n in "ab"
            ),
            25,
        )
        if turn:
            assert all(
                "relay to relay" in (root / (n + ".log")).read_text() for n in "ab"
            )
            progress("TURN relay pair")
            nft("h", "flush", "chain", "ip", "paths", "local")
            wait(lambda: state("direct"))
            wait(
                lambda: all(
                    "ICE released" in (root / (n + ".log")).read_text() for n in "ab"
                )
            )
            progress("native direct with ICE released")
            wait(lambda: (root / "turn.out").read_text().count("lifetime=0") >= 2)
            print("TURN server confirmed both releases")
            stop(client)
            sys.exit(0)
        progress("ICE pair")
        if multi:
            first = next(
                line.split()[-1]
                for line in (root / "a.log").read_text().splitlines()
                if "ICE selected" in line
            )
            assert first in ("wan1", "wan2")
            other = "wan2" if first == "wan1" else "wan1"
            ip("a", "link", "set", first, "down")
            wait(
                lambda: all(
                    any("ICE received ciphertext host to " + kind + " via " + other
                        in (root / (n + ".log")).read_text() for kind in ("host", "prflx"))
                    for n in "ab"
                ),
                25,
            )
            progress("ICE alternate interface")
            samples = list(map(int, stream.read_text().splitlines()))
            print(
                "Largest gap ms",
                round(max(y - x for x, y in pairwise(samples)) / 1e6, 2),
            )
        stop(hub)
        time.sleep(2)
        progress("ICE without hub")
        stop(client)
        sys.exit(0)
    if diagnostic:

        def reported(text):
            return all(text in (root / (n + ".log")).read_text() for n in "ab")

        wait(lambda: reported("outbound unseen, return unknown"))
        nft(
            "h",
            "add",
            "chain",
            "ip",
            "paths",
            "responses",
            "{ type filter hook output priority filter; }",
        )
        nft(
            "h",
            "add",
            "rule",
            "ip",
            "paths",
            "responses",
            "udp",
            "sport",
            "42421",
            "drop",
        )
        nft("h", "flush", "chain", "ip", "paths", "local")
        wait(lambda: reported("outbound seen, return unconfirmed"))
        progress("UDP return blocked")
        nft("h", "flush", "chain", "ip", "paths", "responses")
        wait(lambda: reported("outbound and return confirmed") and state("direct"))
        wait(
            lambda: reported(
                "another port: no reply observed, another IP: no reply observed"
            )
        )
        progress("Registered return only")
        # Change filtering without touching the source NAT mapping.
        for i, (node, router) in enumerate((("a", "r"), ("b", "s")), 1):
            nft(router, "add", "chain", "ip", "nat", "pre",
                "{ type nat hook prerouting priority dstnat; }")
            nft(router, "add", "rule", "ip", "nat", "pre", "ip", "saddr", "192.0.2.1",
                "udp", "sport", "!=", "42421", "udp", "dport", mesh_port(node),
                "dnat", "to", f"10.0.{i}.2")
            nft(router, "add", "rule", "ip", "nat", "forward", "ct", "status", "dnat", "accept")
        wait(lambda: reported("another port: confirmed, another IP: no reply observed"))
        progress("Another source port allowed")
        for i, (node, router) in enumerate((("a", "r"), ("b", "s")), 1):
            nft(router, "add", "rule", "ip", "nat", "pre", "ip", "saddr", "198.51.100.1",
                "udp", "sport", "42421", "udp", "dport", mesh_port(node),
                "dnat", "to", f"10.0.{i}.2")
        wait(lambda: reported("another port: confirmed, another IP: confirmed"))
        progress("Another source IP allowed")
        stop(client)
        sys.exit(0)
    probe = launch("a", "ping.log", "ping", "-n", "-D", "-i", "0.1", "10.77.0.2")
    time.sleep(0.3)
    begin = len(stream.read_text().splitlines())
    nft("h", "flush", "chain", "ip", "paths", "local")
    if dual or v6:
        if dual:
            wait(lambda: state("direct"))
            progress("IPv6 stalled, IPv4")
            assert all("IPv4" in latest(n) for n in "ab")
            cmd(
                *inside(
                    "h",
                    "tc",
                    "qdisc",
                    "add",
                    "dev",
                    "hr",
                    "root",
                    "handle",
                    "1:",
                    "prio",
                )
            )
            cmd(
                *inside(
                    "h",
                    "tc",
                    "qdisc",
                    "add",
                    "dev",
                    "hr",
                    "parent",
                    "1:3",
                    "netem",
                    "delay",
                    "45ms",
                )
            )
            cmd(
                *inside(
                    "h",
                    "tc",
                    "filter",
                    "add",
                    "dev",
                    "hr",
                    "protocol",
                    "ip",
                    "parent",
                    "1:",
                    "prio",
                    "1",
                    "u32",
                    "match",
                    "u32",
                    "0",
                    "0",
                    "flowid",
                    "1:3",
                )
            )
            start = time.monotonic()
        nft("h", "flush", "chain", "ip6", "paths", "local")
        wait(lambda: all("IPv6" in latest(n) for n in "ab"))
        progress("IPv6")
        assert "packets 0 " not in nft("h", "list", "chain", "ip6", "paths", "pass")
        if dual:
            print(
                "IPv4 delayed, IPv6 selected within",
                round(time.monotonic() - start, 2),
                "s",
            )
            cmd(*inside("h", "tc", "qdisc", "del", "dev", "hr", "root"))
            nft("h", "add", "rule", "ip6", "paths", "pass", "drop")
            wait(lambda: all("IPv4" in latest(n) for n in "ab"))
            progress("IPv4 restored")
            wait(
                lambda: (
                    "STUN 3 responses, 1 missing, 3 distinct mappings, address changed, port changed"
                    in (root / "a.log").read_text()
                )
            )
            print(
                next(
                    row
                    for row in (root / "a.log").read_text().splitlines()
                    if row.startswith("STUN ")
                )
            )
        stop(client)
        sys.exit(0)
    if nested:
        wait(lambda: "Possible upstream NAT" in (root / "a.log").read_text())
        time.sleep(5)
        assert "dnat" in nft(
            "r", "list", "chain", "inet", "filter", "prerouting_miniupnpd"
        )
        assert "mapped" not in (root / "b.log").read_text() and state("relay")
        assert "packets 0 " not in nft("o", "list", "chain", "ip", "nat", "post")
        progress("Inner-only mapping rejected behind two NATs")
        stop(client)
        sys.exit(0)
    if mapping:
        wait(lambda: "mapped" in latest("b"), 20)
        assert "dnat" in nft(
            "r", "list", "chain", "inet", "filter", "prerouting_miniupnpd"
        )
        if mapping in ("upnp", "igd1"):
            version = "1" if mapping == "igd1" else "2"
            assert "IGD WANIPConnection v" + version in (root / "a.log").read_text(), (root / "a.log").read_text()
        if mapping == "auto":
            log = (root / "a.log").read_text()
            assert (
                log.index("pcp mapping unavailable")
                < log.index("pmp mapping unavailable")
                < log.index("upnp lease obtained")
            )
            print("PCP and NAT-PMP unavailable, UPnP selected")
        progress(mapping)
        if recovery:
            nft("r", "flush", "chain", "inet", "filter", "prerouting_miniupnpd")
            # Existing conntrack entries still apply DNAT after deleting the rule.
            cmd(*inside("r", prefix / "usr/sbin/conntrack", "-D", "-p", "udp", "-s", "198.51.100.2"))
            wait(lambda: "mapped path withdrawn" in (root / "b.log").read_text(), 20)
            wait(lambda: "Refreshing lease" in (root / "a.log").read_text(), 15)
            wait(
                lambda: (
                    state("direct")
                    and "mapped direct"
                    in (root / "b.log").read_text().split("mapped path withdrawn")[-1]
                    and "dnat"
                    in nft(
                        "r", "list", "chain", "inet", "filter", "prerouting_miniupnpd"
                    )
                ),
                20,
            )
            progress("Mapping cleared, withdrawn and revalidated")
        elif mapping == "pcp":
            import re
            life = int(re.search(r"pcp lease obtained \((\d+) s", (root / "a.log").read_text())[1])
            wait(lambda: (root / "a.log").read_text().count("lease obtained") >= 2, life * 0.75)
            progress("renewed PCP")
        stop(client)
        stop(a)
        if "dnat" in nft(
            "r", "list", "chain", "inet", "filter", "prerouting_miniupnpd"
        ):
            raise AssertionError((root / "a.log").read_text()[-750:])
        print("lease removed")
        sys.exit(0)
    if remap:
        time.sleep(6)
        assert state("relay")
        progress("endpoint-dependent mapping")
        stop(client)
        print(len(stream.read_text().splitlines()), "relay-only echoes", flush=True)
        sys.exit(0)
    wait(lambda: state("direct"))
    progress("direct")
    if idle:
        wait(
            lambda: all(
                "Idle UDP survived 5" in (root / (n + ".log")).read_text() for n in "ab"
            )
        )
        import signal

        client.send_signal(signal.SIGSTOP)
        probe.terminate()
        time.sleep(6.5)
        client.send_signal(signal.SIGCONT)
        progress("after idle interval")
        wait(
            lambda: all(
                "Idle UDP 15 s return not seen" in (root / (n + ".log")).read_text()
                for n in "ab"
            ),
            25,
        )
        progress("9 s NAT timeout, 5 s survived and 15 s missed")
        stop(client)
        stop(a)
        print(
            next(
                row
                for row in (root / "a.log").read_text().splitlines()
                if row.startswith("UDP path checks sent")
            )
        )
        sys.exit(0)
    if roam:
        ip("r", "address", "del", "192.0.2.2/24", "dev", "rh")
        ip("r", "address", "add", "192.0.2.3/24", "dev", "rh")
        ip("r", "route", "replace", "default", "via", "192.0.2.1")
        wait(lambda: "verified endpoint change" in (root / "b.log").read_text(), 30)
        wait(lambda: state("direct"))
        progress("verified new gateway address")
        stop(client)
        sys.exit(0)
    if reflexive:
        assert "verified peer-reflexive port" in (root / "b.log").read_text()
    import signal

    probe.send_signal(signal.SIGINT)
    assert probe.wait(timeout=3) == 0
    print(
        next(
            row
            for row in (root / "ping.log").read_text().splitlines()
            if "packet loss" in row
        ),
        flush=True,
    )
    samples = list(map(int, stream.read_text().splitlines()[begin - 1 :]))
    print(
        "relay to direct max gap ms",
        round(max(y - x for x, y in pairwise(samples)) / 1e6, 2),
        flush=True,
    )
    counters = nft("h", "list", "chain", "ip", "paths", "pass")
    if reflexive:
        assert "50001" in counters and "50002" in counters
        assert "packets 0 " in next(
            row for row in counters.splitlines() if "50001" in row
        )
        assert "packets 0 " not in next(
            row for row in counters.splitlines() if "50002" in row
        )
        print(
            "Peer-only port carried AXIS data, advertised port carried none", flush=True
        )
    else:
        assert "packets 0 " not in counters
    nft("h", "add", "rule", "ip", "paths", "pass", "counter", "drop")
    wait(lambda: state("relay"))
    progress("relay")
    nft("h", "flush", "chain", "ip", "paths", "pass")
    wait(lambda: state("direct"))
    progress("recovered")
    stop(hub)
    time.sleep(4)
    progress("hub offline")
    hub = start("h", True)
    wait(
        lambda: all(
            (root / (n + ".log")).read_text().count("Hub connected") >= 2 for n in "ab"
        )
    )
    progress("hub back")
    stop(client)
    times = list(map(int, stream.read_text().splitlines()))
    print(
        len(times),
        "echoes, largest gap ms",
        round(max(y - x for x, y in pairwise(times)) / 1e6, 2),
    )
