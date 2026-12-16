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
