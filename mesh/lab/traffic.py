"""One continuous TCP connection. No reconnect or application retries."""

import socket
import sys
import time

with socket.socket() as s:
    s.settimeout(8)
    src, dst = sys.argv[2:] if len(sys.argv) == 4 else ("10.77.0.1", "10.77.0.2")
    address = (dst, 28000)
    if sys.argv[1] == "server":
        s.bind(address)
        s.listen()
        print("ready", flush=True)
        with s.accept()[0] as peer:
            while data := peer.recv(4096):
                peer.sendall(data)
    else:
        s.bind((src, 0))
        s.connect(address)
        for i in range(12000 if sys.argv[2:] == ["--rekey"] else 3000):
            data = i.to_bytes(8, "big") * 128
            s.sendall(data)
            received = bytearray()
            while len(received) < len(data):
                part = s.recv(len(data) - len(received))
                if not part:
                    raise EOFError
                received.extend(part)
            if received != data:
                raise ValueError("payload mismatch")
            print(time.monotonic_ns(), flush=True)
            time.sleep(0.02)
        raise TimeoutError("lab did not stop client")
