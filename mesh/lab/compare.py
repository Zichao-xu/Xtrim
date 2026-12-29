# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Compare actual loopback E047 sessions under synthetic allocation traces."""
from collections import defaultdict
from pathlib import Path
import random
import subprocess
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "research"))
from allocation import generated, recorded, BUDGET, SPACE

def compare(binary, rows):
    rows = list(rows)
    result = subprocess.run([binary], text=True, check=True, timeout=180,
                            input="".join(" ".join(map(str, v))+"\n" for _,v in rows),
                            stdout=subprocess.PIPE)
    totals = defaultdict(lambda: [0]*6)
    for (group, (a, b, c, d)), line in zip(rows, result.stdout.splitlines(), strict=True):
        cells = list(map(int, line.split()))
        if len(cells) != 12:
            raise ValueError("incorrect probe budget")
        base = cells[0]
        step = (c - b) % SPACE
        prediction = (c + step) % SPACE if step == (b - a) % SPACE else c
        expected = [c == d, prediction == d, (d - c) % SPACE < BUDGET]
        if cells[:9:3] != expected:
            raise ValueError("native session result disagrees with allocation trace")
        for k,name in enumerate(("reuse","predict","window","birthday")):
            if name == "birthday" and group != "random":
                continue
            ok, packets, size = cells[3*k:3*k+3]
            probes = (2, 2, BUDGET+1, 2*BUDGET)[k]
            replies = packets - probes
            if ok != int(replies > 0) or replies % 2 or replies > 2*BUDGET or size != probes*36 + replies*68:
                raise ValueError("incorrect native check cost")
            t = totals[group,name]
            for i,v in enumerate((1,ok,ok and not base,base and not ok,packets,size)):
                t[i] += v
    print("profile method trials verified gains losses datagrams bytes")
    for key,v in totals.items(): print(*key,*v)

if __name__ == "__main__":
    if sys.argv[2:] == ["--random"]:
        rows = (row for seed in range(10) for row in generated(random.Random(seed))
                if row[0] == "random")
    else:
        rows = recorded(sys.argv[2]) if len(sys.argv) > 2 else generated(random.Random(42))
    compare(sys.argv[1], rows)
