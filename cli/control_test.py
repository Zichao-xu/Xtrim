# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Two apps and the command line share one macOS service (docs/control-api.md). Installs it: disposable Mac only, as root."""
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess as sp
import sys
import threading
import time

program, home = Path(sys.argv[1]).resolve(), Path("/Library/Xtrim/xtrim")
if os.environ.get("DISPOSABLE_MAC") != "yes" or home.exists():
    sys.exit("Refusing to touch the Xtrim service of this Mac")
assert sys.platform == "darwin" and os.getuid() == 0
api = {}
example = re.search(r"```python\n(.*?)```", (Path(__file__).parents[1] / "docs/control-api.md").read_text(), re.S)[1]
exec(example.split("\ncode, text")[0], api)  # the published client, word for word


def request(line, secret="", uid=int(os.environ.get("SUDO_UID", 0))):
    os.seteuid(uid)  # apps run as the user
    try:
        return api["request"](line, secret)
    finally:
        os.seteuid(0)


def ok(line, secret=""):
    code, text = request(line, secret)
    assert code == 0, (line, text)
    return text


def state():
    text = ok("state")
    assert text.startswith("{"), text  # no diagnostics in the reply
    return json.loads(text)


def cli():
    return json.loads(sp.check_output([home, "peers", "--json"], text=True))


def pid():
    out = sp.run(["launchctl", "print", "system/xtrim"], capture_output=True, text=True).stdout
    found = re.search(r"^\tpid = (\d+)", out, re.M)
    return found and int(found[1])


def until(check, what):
    for _ in range(100):
        if check():
            return
        time.sleep(.2)
    sys.exit(f"Timed out: {what}\n{sp.run(['tail', '-20', '/var/log/xtrim.log'], capture_output=True, text=True).stdout}")


def connected():
    s = state()
    me = next(m["ip"] for m in s["network"]["members"] if m["self"])
    return s["running"] and any(f"{me}/32" in t["addresses"] for t in s["tunnels"])


def install(path=program):
    return sp.run([path, "install"], capture_output=True, text=True)


assert install().returncode == 0
s = state()
assert s["api"] == 1 and s["network"] is None and not s["running"], s
code, text = request("later")
assert code == 1 and "unsupported request" in text, text
code, text = request("state", uid=4294967294)  # nobody
assert code == 1 and "administrator" in text, text
print("Installed; unknown requests and other users are refused")

ok("create", "fixture-passphrase")
until(connected, "connection")
members = state()["network"]["members"]
assert cli()["members"] == members and len(members) == 1
ip = members[0]["ip"]
sp.run([home, "mesh", "set-exit", ip, "192.0.2.1"], input="fixture-passphrase\n", text=True, check=True, capture_output=True)
# This Mac as its own exit: the choice is stored and shown, and no route of the machine changes.
for choice in (ip, "off"):
    ok(f"exit {choice}")
    want = "" if choice == "off" else choice
    assert state()["network"]["exit"] == want == cli()["exit"]
sp.run([home, "exit", ip], check=True, capture_output=True)
assert state()["network"]["exit"] == ip
ok("exit off")
print("An exit chosen in an app or on the command line shows in both")

for _ in range(3):
    both = [threading.Thread(target=api["request"], args=(f"exit {c}",)) for c in (ip, "off")]
    for t in both: t.start()
    for t in both: t.join()
    seen = {state()["network"]["exit"], state()["network"]["exit"], cli()["exit"]}
    assert len(seen) == 1 and seen <= {ip, ""}, seen
ok("exit off")
until(connected, "connection after competing choices")
print("Competing choices leave one result for everybody")

before = pid()
apps = [sp.Popen([sys.executable, "-c", example.split("\ncode, text")[0] + "\nwhile True: request('state')"]) for _ in range(2)]
apps.append(sp.Popen([sys.executable, "-c", example.split("\ncode, text")[0] + "\nrequest('invite', 'fixture-passphrase')"]))
waiting = lambda: sp.run(["pgrep", "-f", "xtrim (mesh )?invite"], capture_output=True).returncode == 0
until(waiting, "a waiting invitation")
for app in apps:
    app.send_signal(signal.SIGKILL)
    app.wait()
until(lambda: not waiting(), "the invitation of a killed app to stop")
assert pid() == before and connected()
print("Killed apps leave the connection alone, and their unfinished request ends")

ok("down")
assert not state()["running"] and pid() is None
ok("up")
until(connected, "connection after up")

real = home.read_bytes()
network = state()["network"]
for version, replaced in ((999, False), (1, True)):
    home.write_text(f"#!/bin/sh\necho 'Xtrim {version} (darwin/arm64), AXIS test'\n")
    result = install()
    assert (result.returncode == 0) == replaced, (version, result)
    assert (home.read_bytes() == real) == replaced
    if not replaced:
        assert "newer Xtrim is already installed" in result.stderr
until(connected, "connection after an update")
assert state()["network"] == network
print("An older app cannot replace a newer service; an update keeps the network")

for name in ("xtrim", "xtrim.control"):
    sp.run(["launchctl", "bootout", f"system/{name}"], capture_output=True)
    Path(f"/Library/LaunchDaemons/{name}.plist").unlink()
shutil.rmtree(home.parent)
print("Shared service PASS")
