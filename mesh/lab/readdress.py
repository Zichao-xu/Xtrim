# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""A gateway redials onto a new public address while its member is away.

R holds the public address itself. Its signed exit endpoint goes stale, and a
proxy on R gives half the observers a second port on the new address. B, behind
its own NAT, has only the old roster and must still find R within one attempt.
"""
import os
import subprocess as sp
import sys
import time
from pathlib import Path

ATTEMPT = 25  # seconds a client waits before it gives the previous exit back


def exercise(app, root, inside, launch, stop, wait, ip, nft):
    from managed import Managed
    mesh = Managed(app, root, inside, launch, wait)
    lab = Path(__file__).resolve().parent
    for proto, dport in (("udp", "42420-42421"), ("tcp", "42420")):
        nft("r", "add", "rule", "ip", "nat", "input", proto, "dport", dport, "accept")
    nft("r", "add", "rule", "ip", "nat", "input", "iifname", "axis0", "accept")
    nft("r", "add", "rule", "ip", "nat", "input", "ct", "state", "established,related", "accept")

    mesh.run("r", "create", root/"net", data="fixture\n")
    gateway = mesh.address("r")
    mesh.run("r", "set-exit", gateway, "192.0.2.2", data="fixture\n")
    r = mesh.tunnel("r", "connect")
    wait(lambda: "Signed peer routes ready" in mesh.log("r"))
    b = mesh.enroll("b", "r")

    def ping():
        return sp.run(inside("b", "ping", "-c1", "-W1", gateway), timeout=3,
                      stdout=sp.DEVNULL, stderr=sp.DEVNULL).returncode == 0
    wait(ping)
    stop(b)
    stop(r)

    ip("r", "addr", "add", "192.0.2.9/24", "dev", "rh")
    ip("r", "addr", "del", "192.0.2.2/24", "dev", "rh")
    ip("r", "addr", "replace", "192.0.2.9/24", "dev", "rh")
    ip("r", "route", "replace", "default", "via", "192.0.2.1")
    launch("h", "direct.log", sys.executable, lab/"observer.py", "192.0.2.1", "3478")
    launch("h", "proxied.log", sys.executable, lab/"observer.py", "192.0.2.1", "3479", "different")
    launch("h", "broker.log", sys.executable, lab/"hint_broker.py", "192.0.2.1")
    wait(lambda: "ready" in mesh.log("broker"))
    os.environ["AXIS_INVITE_STUN"] = "192.0.2.1:3478,192.0.2.1:3479"
    os.environ["AXIS_HINT_MQTT"] = "192.0.2.1:1883"
    mesh.tunnel("r", "connect")
    wait(lambda: "Signed peer routes ready" in mesh.log("r"))
    # Start B after R's first exchange ended, in the longest silence R leaves.
    time.sleep(float(os.environ.get("LAB_READDRESS_PHASE", "31")))
    started = time.monotonic()
    mesh.tunnel("b", "connect")
    wait(ping, ATTEMPT)
    print("Member found the gateway on its new address in %.1f s" % (time.monotonic() - started))
