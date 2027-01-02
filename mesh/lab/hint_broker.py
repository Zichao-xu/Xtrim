# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Strict address-only MQTT fixture inside the isolated WAN namespace."""
import asyncio
import sys

rooms = {}

async def client(reader, writer):
    topics = set()
    try:
        assert await reader.readexactly(14) == bytes.fromhex("100c00044d515454040200000000")
        writer.write(bytes.fromhex("20020000"))
        while True:
            head = await reader.readexactly(2)
            frame = head + await reader.readexactly(head[1])
            if head == bytes.fromhex("8225"):
                # One connection subscribes once for every member, each with its own identifier.
                assert any(frame[2:4]) and frame[4:6] == bytes.fromhex("0020") and not frame[-1]
                topics.add(frame[6:-1])
                rooms.setdefault(frame[6:-1], set()).add(writer)
                writer.write(bytes.fromhex("9003") + frame[2:4] + b"\0")
                continue
            assert frame[:4] == bytes.fromhex("30700020") and frame[4:36] in topics
            for peer in list(rooms[frame[4:36]]):
                bad = frame[:-1] + bytes([frame[-1] ^ 1])
                peer.write(bad + frame)
            print("hint", flush=True)
    except (asyncio.IncompleteReadError, ConnectionError):
        pass
    finally:
        for topic in topics:
            rooms[topic].discard(writer)
        writer.close()

async def main():
    async with await asyncio.start_server(client, sys.argv[1], 1883) as server:
        print("ready", flush=True)
        await server.serve_forever()

asyncio.run(main())
