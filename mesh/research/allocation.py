# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Offline allocation replay. No networking, endpoint data or candidate output."""

import argparse
import csv
import random
from collections import defaultdict

BUDGET = 8
SPACE = 64512


def generated(rng):
    for profile in ("stable", "sequential", "shared", "random"):
        for _ in range(1000):
            value = rng.randrange(SPACE)
            values = [value]
            for _ in range(3):
                step = {
                    "stable": 0,
                    "sequential": 1,
                    "shared": rng.randint(1, 32),
                    "random": rng.randrange(SPACE),
                }[profile]
                values.append((values[-1] + step) % SPACE)
            yield profile, values


def recorded(path):
    with open(path, newline="") as f:
        for name, *row in csv.reader(f):
            values = list(map(int, row))
            if (
                not name.isalnum()
                or len(values) != 4
                or not all(0 <= p < SPACE for p in values)
            ):
                raise ValueError(
                    "expected an anonymous group and four normalized observations"
                )
            yield name, values


def replay(rows, rng):
    totals = defaultdict(lambda: [0] * 6)
    for name, (a, b, c, d) in rows:
        result = totals[name]
        base = c == d
        steady = (b - a) % SPACE == (c - b) % SPACE
        hit = steady and (d - c) % SPACE == (c - b) % SPACE
        nearby = 0 < (d - c) % SPACE <= BUDGET
        # Independent draws in the same abstract space, never emitted.
        collision = bool(
            set(rng.sample(range(SPACE), BUDGET))
            & set(rng.sample(range(SPACE), BUDGET))
        )
        for i, value in enumerate(
            (
                1,
                base,
                hit,
                hit and not base,
                nearby and not base,
                collision and not base,
            )
        ):
            result[i] += int(value)
    return totals


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--observations")
    args = parser.parse_args()
    rows = (
        recorded(args.observations)
        if args.observations
        else generated(random.Random(42))
    )
    print("group trials stable predicted extra_predicted extra_window extra_collision")
    for group, counts in replay(rows, random.Random(17)).items():
        print(group, *counts)
