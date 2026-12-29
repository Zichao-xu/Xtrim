# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Strict address-only MQTT fixture inside the isolated WAN namespace."""
import asyncio
import sys

rooms = {}

async def client(reader, writer):
    room = set()
    try:
        assert await reader.readexactly(14) == bytes.fromhex("100c00044d515454040200000000")
        writer.write(bytes.fromhex("20020000"))
        sub = await reader.readexactly(39)
        assert sub[:6] == bytes.fromhex("822500010020") and not sub[-1]
        room = rooms.setdefault(sub[6:-1], set())
        room.add(writer)
        writer.write(bytes.fromhex("9003000100"))
        while True:
            frame = await reader.readexactly(114)
            assert frame[:4] == bytes.fromhex("30700020") and frame[4:36] == sub[6:-1]
            for peer in list(room):
                bad = frame[:-1] + bytes([frame[-1] ^ 1])
                peer.write(bad + frame)
            print("hint", flush=True)
    except (asyncio.IncompleteReadError, ConnectionError):
        pass
    finally:
        room.discard(writer)
        writer.close()

async def main():
    async with await asyncio.start_server(client, sys.argv[1], 1883) as server:
        print("ready", flush=True)
        await server.serve_forever()

asyncio.run(main())
