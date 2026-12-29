# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""A restarted member pairs again at once, also with slow DNS. Replayed requests stay bounded."""
import os
import socket
import sys
import time
from pathlib import Path

from managed import Managed

LEASE, BURST = 15, 4
# Record pair requests ("N") on their way out, or send recorded ones again.
CAPTURE = r"""
import socket, sys
s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(3))
s.bind((sys.argv[1], 0))
while True:
    b, meta = s.recvfrom(2048)
    if meta[2] != 4 or b[12:14] != b"\x08\x00" or b[23] != 17: continue
    ip = 14 + (b[14] & 15) * 4
    data = b[ip+8:ip+int.from_bytes(b[ip+4:ip+6], "big")]
    if data[:5] == b"AXK7N":
        print(*(int.from_bytes(b[ip+k:ip+k+2], "big") for k in (0, 2)), data.hex(), flush=True)
"""
REPLAY = r"""
import socket, struct, sys, time
host, src, dst, seconds, *frames = sys.argv[1:]
s = socket.socket(socket.AF_INET, socket.SOCK_RAW, socket.IPPROTO_UDP)
end = time.monotonic() + float(seconds)
while time.monotonic() < end:
    for f in map(bytes.fromhex, frames):
        s.sendto(struct.pack("!4H", int(src), int(dst), 8 + len(f), 0) + f, (host, 0))
        time.sleep(.05)
"""
# Answer every A query late with an unused address.
SLOW_DNS = r"""
import socket, sys, threading
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind((sys.argv[1], 53))
print("up", flush=True)
while True:
    q, peer = s.recvfrom(512)
    a = q[:2] + bytes.fromhex("81800001000100000000") + q[12:] + bytes.fromhex("c00c000100010000003c0004c000024d")
    threading.Timer(float(sys.argv[2]), s.sendto, (a, peer)).start()
"""


def exercise(binary, root, devices, ips, ns, cmd, launch, stop, ping):
    def wait(test, seconds=20):
        end = time.monotonic() + seconds
        while not test():
            if time.monotonic() > end:
                raise AssertionError([p.read_text()[-600:] for p in root.glob("*.log")])
            time.sleep(.02)

    def inside(n, *args):
        return ("ip", "netns", "exec", ns[n], *args)

    mesh = Managed(binary, root, inside, launch, wait)
    mesh.run("a", "create", root/"net", data="fixture\n")
    procs = {"a": mesh.tunnel("a", "connect")}
    wait(lambda: "Signed peer routes ready" in mesh.log("a"))
    procs["b"] = mesh.enroll("b", "a")
    ids = {}
    for n in "ab":
        me = next(row for row in mesh.members(n) if row["self"])
        ips[n], ids[n] = me["ip"], me["id"]
    # The smaller identity leads every exchange, so the other one has to ask.
    leader, asker = sorted("ab", key=ids.get)
    outer = {"a": "192.0.2.1", "b": "192.0.2.2"}

    def ready(n):
        return mesh.log(n).count(" authenticated pair ready")

    wait(lambda: ready("a") and ready("b"))
    launch(asker, "capture.log", sys.executable, "-c", CAPTURE, devices[asker])
    time.sleep(.5)

    def restart(n):
        other = leader if n == asker else asker
        before = ready(other)
        stop(procs[n])
        began = time.monotonic()
        procs[n] = mesh.tunnel(n, "connect")  # truncates its log
        wait(lambda: ready(other) > before and ready(n))
        wait(lambda: not ping(n, n, other))
        return round(time.monotonic() - began, 2)

    took = [restart(asker) for _ in range(BURST)]
    print("Restarted asking member paired in", *took, "s", flush=True)
    assert max(took) < 5, took
    took = restart(leader)
    print("Restarted leading member paired in", took, "s", flush=True)
    assert took < 5, took

    time.sleep(LEASE)  # let the budget recover
    # Slow DNS must not hold back the tunnel, and names must not add up.
    config, delay = Path("/etc/netns")/ns[asker], 3
    config.mkdir(parents=True)
    (config/"resolv.conf").write_text(f"nameserver {outer[leader]}\n")
    launch(leader, "dns.log", sys.executable, "-c", SLOW_DNS, outer[leader], str(delay))
    wait(lambda: "up" in (root/"dns.log").read_text())
    names = {"AXIS_INVITE_STUN": "one.test:3478,two.test:3478,three.test:3478,four.test:3478",
             "AXIS_HINT_MQTT": "five.test:1883,six.test:1883"}
    saved = {k: os.environ.get(k, "") for k in names}
    os.environ.update(names)
    try:
        took = restart(asker)
        assert "Discovery endpoints" not in mesh.log(asker), mesh.log(asker)
        began = time.monotonic()
        wait(lambda: "Discovery endpoints: " in mesh.log(asker))
        waited = took + time.monotonic() - began
    finally:
        os.environ.update(saved)
        (config/"resolv.conf").unlink()
        config.rmdir()
    print("With DNS", delay, "s late: paired in", took, "s, names known after", round(waited, 2), "s", flush=True)
    assert took < delay and waited < 2 * delay

    # Record the current ports with one more start.
    restart(asker)
    frames = {}
    for line in (root/"capture.log").read_text().splitlines():
        src, dst, data = line.split()
        frames[data[-32:]] = data
    assert len(frames) > BURST, len(frames)
    # Send them again from the asker's exact endpoint, the only source the leader accepts.
    before, seconds = ready(leader), 40
    source = launch(asker, "replay.log", sys.executable, "-c", REPLAY,
                    outer[leader], src, dst, str(seconds), *frames.values())
    lost = sent = 0
    while source.poll() is None:
        sent += 1
        lost += bool(ping(asker, asker, leader))
        time.sleep(.1)
    assert source.returncode == 0, (root/"replay.log").read_text()
    count = ready(leader) - before
    # A replay could always force one exchange per lease. Early ones add a burst and one per lease.
    limit = BURST + 2 * (seconds // LEASE + 1)
    print("Replayed requests caused", count, "exchanges in", seconds, "s, limit", limit,
          "pings lost", lost, "of", sent, flush=True)
    assert 0 < count <= limit and lost <= sent // 10
    assert not ping(asker, asker, leader)
