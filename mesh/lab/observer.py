# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""STUN Binding fixture. Bind only inside the isolated lab."""

import socket
import struct
import sys

cookie = 0x2112A442
if sys.argv[3:] == ["tcp"]:
    with socket.create_server((sys.argv[1], int(sys.argv[2]))) as server:
        print("ready", flush=True)
        while True:
            peer, (host, port) = server.accept()
            with peer:
                peer.settimeout(5)
                try:
                    data = peer.recv(1024)
                except OSError:
                    continue
                if len(data) == 20 and data[:8] == struct.pack("!HHI", 1, 0, cookie):
                    peer.sendall(struct.pack("!HHI12sHHHHI", 0x101, 12, cookie, data[8:], 32, 8, 1, port ^ (cookie >> 16),
                                             int.from_bytes(socket.inet_aton(host), "big") ^ cookie))
                    print(host, port, flush=True)
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
    s.bind((sys.argv[1], int(sys.argv[2])))
    while True:
        data, (host, port) = s.recvfrom(1024)
        if len(data) != 20 or data[:8] != struct.pack("!HHI", 1, 0, cookie):
            continue
        observed = "198.51.100.33" if sys.argv[3:] == ["split"] else host
        observed_port = port if len(sys.argv) == 3 else port ^ 1
        response = struct.pack(
            "!HHI12sHHHHI",
            0x101,
            12,
            cookie,
            data[8:],
            32,
            8,
            1,
            observed_port ^ (cookie >> 16),
            int.from_bytes(socket.inet_aton(observed), "big") ^ cookie,
        )
        if len(sys.argv) > 3:
            # An invalid transaction reporting the real port must be ignored.
            bad = bytearray(response)
            bad[8] ^= 1
            bad[27] ^= 1
            s.sendto(bad, (host, port))
        s.sendto(response, (host, port))
        print(host, port, observed_port, flush=True)
