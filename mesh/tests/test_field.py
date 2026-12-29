# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
import io
import unittest

from lab.field import FIELDS, summarize


class FieldTests(unittest.TestCase):
    def test_denominator(self):
        stream = io.StringIO(",".join(FIELDS) + "\n")
        stream.seek(0, 2)
        for i, (result, delay) in enumerate(
            [
                ("native", 1),
                ("relay", 300),
                ("failed", 0),
                ("direct", 10001),
                ("direct", 10000),
            ]
        ):
            checked = "no" if result == "failed" else "yes"
            stream.write(f"g,{i},m,{result},{checked},{delay},1,20,1,64,sample\n")
        stream.seek(0)
        self.assertEqual(next(summarize(stream))[2:9], [5, 1, 4, 1, 1, 1, 4])

    def test_no_unverified_success(self):
        stream = io.StringIO(",".join(FIELDS) + "\ng,1,m,direct,no,10,3,1,5,60,\n")
        with self.assertRaises(ValueError):
            list(summarize(stream))

    def test_carrier_observations(self):
        import random
        from pathlib import Path
        from research.allocation import recorded, replay

        path = Path(__file__).resolve().parents[1] / "research" / "carrier.csv"
        rows = list(recorded(path))
        totals = replay(rows, random.Random(17))
        self.assertEqual(
            {name: counts[:4] for name, counts in totals.items()},
            {
                "shared0": [8, 8, 8, 0],
                "shared1": [8, 8, 8, 0],
                "cell0": [16, 0, 0, 0],
                "cell1": [8, 0, 0, 0],
            },
        )
        for group, labels in rows:
            self.assertEqual(labels[0], 0)
            self.assertEqual(len(set(labels)), 4 if group.startswith("cell") else 1)
