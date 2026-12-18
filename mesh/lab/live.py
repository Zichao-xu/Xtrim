"""A and B keep one TCP socket and both key timestamps through signed edits."""
import signal
import sys
import time
from pathlib import Path
from sessions import session_stamps


def exercise(binary, root, devices, ips, ns, cmd, launch, stop, ping):
    net = root / "current"
    procs = {}
    traffic = Path(__file__).with_name("traffic.py")

    def wait(test):
        deadline = time.monotonic() + 10
        while not test():
            if time.monotonic() > deadline:
                raise AssertionError([p.read_text()[-750:] for p in root.glob("*.log")])
            time.sleep(0.05)

    def card(n):
        (root / (n + ".json")).write_text(cmd(binary, "--home", root / n, "init", ips[n]))

    def sign(version, names):
        table = root / "map"
        table.write_text("".join(
            f"{ips[n]} member-{n} 192.0.2.{i} peer\n" for i, n in enumerate(names, 1)))
        out = root / str(version)
        cmd(binary, "--home", root / "admin", "sign", out, "--version", str(version),
            "--map", table, *(root / (n + ".json") for n in names))
        publish(out)

    def publish(out):
        link = root / "next"
        link.symlink_to(out)
        link.replace(net)

    def start(n):
        procs[n] = launch(
            n, n + ".log", "unshare", "--mount", "--propagation", "private",
            "sh", "-ec", 'mount --bind "$1" /run/axis; shift; exec "$@"',
            "mesh", root / (n + "-run"), binary, "--home", root / n, "connect", net, "--watch")
        wait(lambda: "Signed peer routes ready" in (root / (n + ".log")).read_text())

    def apply(message, names="ab"):
        for n in names:
            procs[n].send_signal(signal.SIGHUP)
            wait(lambda: message in (root / (n + ".log")).read_text())

    def stable(label):
        stream = root / "stream"
        before = len(stream.read_text().splitlines())
        wait(lambda: len(stream.read_text().splitlines()) >= before + 12)
        assert client.poll() is None and server.poll() is None
        assert stamps == session_stamps(root)
        print(label, "A-B stable", flush=True)

    for n in "abc":
        card(n)
    sign(1, "ab")
    for n in "ab":
        start(n)
    wait(lambda: not ping("a", "a", "b"))
    server = launch("b", "server.log", sys.executable, traffic, "server")
    wait(lambda: "ready" in (root / "server.log").read_text())
    client = launch("a", "stream", sys.executable, traffic, "client")
    stamps = session_stamps(root)
    stable("before")
    old = ips["c"]
    for v, label in enumerate(("add", "update", "revoke", "readmit", "retire"), 2):
        if v == 3:
            ips["c"] = ips["new"]
            card("c")
        revoke = v in (4, 6)
        sign(v, "ab" if revoke else "abc")
        apply(f"Applied signed roster {v}", "abc" if v == 3 else "ab")
        if not revoke and v != 3:
            if v == 5:
                stop(procs["c"])
            start("c")
        if v == 3:
            local = cmd("ip", "-n", ns["c"], "-br", "addr", "show", "dev", "axis0")
            assert old not in local and ips["c"] in local
            routes = cmd("ip", "-n", ns["c"], "route", "show", "dev", "axis0")
            assert all(ips[n] in routes for n in "ab"), routes
        for n in "ab":
            routes = cmd("ip", "-n", ns[n], "route", "show", "dev", "axis0")
            if v >= 3:
                assert old not in routes, routes
            if revoke:
                assert ips["c"] not in routes and ping("c", "c", n)
            else:
                wait(lambda: not ping(n, n, "c") and not ping("c", "c", n))
        stable(label)
        if v == 4:
            publish(root / "3")
            apply("Ignored stale roster")
            assert ping("c", "c", "a")
            path = net / "members.pq"
            path.write_bytes(path.read_bytes()[:-1] + b"xx")
            apply("Ignored unsigned or foreign roster")
            stable("rollback and tamper rejected")
    for n in "ab":
        log = (root / (n + ".log")).read_text()
        print(n, "kernel" if "on the kernel data path" in log else "userspace")
