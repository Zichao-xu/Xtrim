"""Inspect the two ends of one live AXIS session."""

def session_stamps(root):
    import json
    import socket

    pairs = []
    for n in "ab":
        with socket.socket(socket.AF_UNIX) as sock:
            sock.settimeout(2)
            sock.connect(str(root / (n + "-run") / "axis0.sock"))
            sock.sendall(b"get=1\n\n")
            data = b""
            while not data.endswith(b"\n\n"):
                part = sock.recv(4096)
                assert part
                data += part
            peer = "b" if n == "a" else "a"
            key = json.loads((root / (peer + ".json")).read_text())["key"]
            stanza = (
                data.decode()
                .split("\npublic_key=" + key + "\n", 1)[1]
                .split("\npublic_key=", 1)[0]
            )
            values = dict(row.split("=", 1) for row in stanza.splitlines() if row)
            stamp = (
                int(values["last_handshake_time_sec"]),
                int(values["last_handshake_time_nsec"]),
            )
            assert stamp[0]
            pairs.append(stamp)
    return pairs
