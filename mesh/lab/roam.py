# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Run #45/#46 on the simulated wire. Add --compare-v66 with local Git history."""
import os
import re
import subprocess
import sys
from pathlib import Path

runner = Path(__file__).resolve().parents[1] / "tests/connect.sh"
row = re.compile(r"Roam (ok|FAIL): RTT=(\d+) outage=(\d+) event=([01]) verified=(-?\d+) delivered=(-?\d+) ms")


def run(sweep, old=False):
    env = os.environ.copy()
    env.pop("XTRIM_ROAM_SWEEP", None)
    if sweep:
        env["XTRIM_ROAM_SWEEP"] = "1"
    p = subprocess.run(["sh", runner, "--roam-v66" if old else "--roam-only"],
                       env=env, text=True, capture_output=True)
    if p.returncode != int(old) or (old and "connect test: stale roster after network change" not in p.stderr):
        raise SystemExit(p.stdout + p.stderr + "Unexpected Connect test result")
    cases = [[], []]
    for line in p.stdout.splitlines():
        if not line.startswith("Roam "):
            continue
        match = row.fullmatch(line)
        if not match:
            raise SystemExit("Malformed result: " + line)
        result, *values = match.groups()
        rtt, outage, event, proof, data = map(int, values)
        failed = result == "FAIL"
        if failed != (data < 0) or (failed and not old) or (not failed and not 0 <= proof <= data):
            raise SystemExit("Unexpected recovery: " + line)
        if event and proof > 2 * rtt:
            raise SystemExit("Path verification exceeded two round trips: " + line)
        cases[event].append(((rtt, outage), failed))
    plain, moved = cases
    if not plain or moved != ([] if old else plain):
        raise SystemExit("Missing or mismatched event and timer cases")
    return plain


if __name__ == "__main__":
    if sys.argv[1:] not in ([], ["--compare-v66"]):
        raise SystemExit("usage: python3 mesh/lab/roam.py [--compare-v66]")
    fixed = run(False)
    current = run(True)
    seeded = len(current) - len(fixed)
    if current[:len(fixed)] != fixed or seeded < 100:
        raise SystemExit("Incomplete seeded outage sweep")
    print(f"Current: {len(current)} passes per mode including {seeded} seeded outages. "
          "All network-change proofs within two RTTs; bidirectional payloads received.", flush=True)
    if sys.argv[1:]:
        old = run(True, old=True)
        failures = sum(failed for _, failed in old[len(fixed):])
        if not failures or [case for case, _ in old] != [case for case, _ in current]:
            raise SystemExit("v66 did not reproduce the failure on the same timer cases")
        print(f"v66: {failures}/{seeded} matching seeded timer cases failed as expected.")
