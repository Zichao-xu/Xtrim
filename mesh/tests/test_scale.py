# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
import tempfile
import unittest
from pathlib import Path

from lab.managed import udp_overflows


class ScaleTests(unittest.TestCase):
    def test_receive_overflows(self):
        # InErrors already includes RcvbufErrors. Count only the latter,
        # including drops on a socket closed before the next snapshot.
        with tempfile.TemporaryDirectory() as tmp:
            net = Path(tmp)
            snmp = net / "snmp"
            snmp.write_text("Udp: InErrors RcvbufErrors SndbufErrors\nUdp: 9 5 1\n")
            self.assertEqual(udp_overflows(net), 5)
            (net / "snmp6").write_text("Udp6InErrors 6\nUdp6RcvbufErrors 2\n")
            before = udp_overflows(net)
            self.assertEqual(before, 7)
            snmp.write_text("Udp: RcvbufErrors InErrors SndbufErrors\nUdp: 8 12 1\n")
            self.assertEqual(udp_overflows(net) - before, 3)
