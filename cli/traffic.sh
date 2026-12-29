#!/bin/bash
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Run as root in a disposable Linux VM. Two isolated userspace Xtrim nodes.
set -euo pipefail
if [ -e /var/run/axis/axis0.sock ] || [ -e /var/run/axis/axis1.sock ]; then
 echo "Use a VM with unused axis0 and axis1 sockets" >&2; exit 1
fi
xtrim=$(realpath "$1")
tmp=$(mktemp -d)
a=ax-a-$$ b=ax-b-$$
pids=()
cleanup(){
 for p in "${pids[@]}"; do kill "$p" 2>/dev/null || true; done
 wait || true
 ip netns del "$a" || true
 ip netns del "$b" || true
 rm -r "$tmp"
}
trap cleanup EXIT
ip netns add "$a"
ip netns add "$b"
ip -n "$a" link add outer type veth peer name outer2 netns "$b"
ip -n "$a" addr add 192.0.2.1/30 dev outer
ip -n "$b" addr add 192.0.2.2/30 dev outer2
ip -n "$a" link set outer up
ip -n "$b" link set outer2 up
# The two network namespaces share a filesystem. Reserve axis0 on node B.
ip -n "$b" link add axis0 type dummy
"$xtrim" init "$tmp/a.conf" >/dev/null
"$xtrim" init "$tmp/b.conf" >/dev/null
"$xtrim" pair "$tmp/a.conf" "$tmp/b.conf.pub" "$tmp/pair"
for i in 1 2; do
 n=$a f=$tmp/a.conf k=$tmp/b.conf.pub
 if [ "$i" = 2 ]; then n=$b f=$tmp/b.conf k=$tmp/a.conf.pub; fi
 printf 'Address = 198.51.100.%s/32\nListenPort = 51820\nLanes = 1\n' "$i" >> "$f"
 "$xtrim" peer add "$f" "$k" "$tmp/pair" "198.51.100.$((3-i))/32" "192.0.2.$((3-i)):51820"
 ip netns exec "$n" "$xtrim" up -f "$f" &
 pids+=($!)
done
sleep 1
ip netns exec "$a" "$xtrim" ping 198.51.100.2
ip netns exec "$b" "$xtrim" ping 198.51.100.1
for i in 0 1; do
 n=$a; if [ "$i" = 1 ]; then n=$b; fi
 ip netns exec "$n" "$xtrim" netcheck "axis$i"
 ip netns exec "$n" "$xtrim" status "axis$i" --json | python3 -c '
import json,sys
t,=json.load(sys.stdin)
p,=t["peers"]
assert p["protocol_version"] == 247
print(t["interface"], t["addresses"], p["rx_bytes"],p["tx_bytes"])
assert t["addresses"] and p["last_handshake_time_sec"] and min(p["rx_bytes"],p["tx_bytes"])>0'
done
