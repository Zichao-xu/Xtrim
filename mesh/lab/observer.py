"""STUN Binding fixture. Bind only inside the isolated lab."""

import socket
import struct
import sys

cookie = 0x2112A442
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
    s.bind((sys.argv[1], int(sys.argv[2])))
    while True:
        data, (host, port) = s.recvfrom(1024)
        if len(data) != 20 or data[:8] != struct.pack("!HHI", 1, 0, cookie):
            continue
        response = struct.pack(
            "!HHI12sHHHHI",
            0x101,
            12,
            cookie,
            data[8:],
            32,
            8,
            1,
            port ^ (cookie >> 16),
            int.from_bytes(socket.inet_aton(host), "big") ^ cookie,
        )
        s.sendto(response, (host, port))
        print(port, flush=True)
