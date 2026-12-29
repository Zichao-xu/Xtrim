# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Aggregate anonymized, independently verified traversal trials offline."""

import csv
import math
import statistics
import sys
from collections import defaultdict

FIELDS = [
    "group",
    "trial",
    "method",
    "result",
    "bidirectional",
    "setup_ms",
    "probes",
    "probe_bytes",
    "cpu_ms",
    "peak_kib",
    "reason",
]


def summarize(stream):
    reader = csv.DictReader(stream)
    if reader.fieldnames != FIELDS:
        raise ValueError("expected columns " + ",".join(FIELDS))
    groups = defaultdict(list)
    seen = set()
    for row in reader:
        key = tuple(row[k] for k in FIELDS[:3])
        outcome = row["result"]
        if (
            key in seen
            or not all(v and v.isalnum() for v in key)
            or outcome not in ("native", "direct", "relay", "failed")
            or row["bidirectional"] not in ("yes", "no")
            or (outcome == "failed") != (row["bidirectional"] == "no")
            or (outcome in ("relay", "failed") and not row["reason"])
        ):
            raise ValueError(f"invalid or duplicate trial on line {reader.line_num}")
        seen.add(key)
        metrics = [int(row[k]) for k in FIELDS[5:10]]
        if min(metrics) < 0:
            raise ValueError("negative metric")
        groups[key[0], key[2]].append((outcome, *metrics))
    for (group, method), rows in sorted(groups.items()):
        latency = sorted(r[1] for r in rows if r[0] == "direct" and r[1] <= 10000)
        native, relay, failed = (
            sum(r[0] == kind for r in rows) for kind in ("native", "relay", "failed")
        )
        attempts = len(rows) - native
        yield [
            group,
            method,
            len(rows),
            native,
            attempts,
            len(latency),
            relay,
            failed,
            len(rows) - failed,
            *(
                latency[math.ceil(len(latency) * p / 100) - 1] if latency else ""
                for p in (50, 95, 99)
            ),
            *(round(statistics.mean(r[i] for r in rows), 2) for i in (2, 3, 4)),
            max(r[5] for r in rows),
        ]


if __name__ == "__main__":
    out = csv.writer(sys.stdout)
    out.writerow(
        [
            "group",
            "method",
            "trials",
            "native",
            "traversal",
            "direct10s",
            "relay",
            "failed",
            "connected",
            "p50_ms",
            "p95_ms",
            "p99_ms",
            "mean_probes",
            "mean_bytes",
            "mean_cpu_ms",
            "peak_kib",
        ]
    )
    out.writerows(summarize(sys.stdin))
