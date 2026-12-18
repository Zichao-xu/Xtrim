#!/bin/sh
set -eu
m=$1
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
i=1
while [ "$i" -le 100 ]; do
    "$m" --home "$d/h$i" init "10.222.0.$i" >"$d/$i.card"
    if [ "$i" -le 50 ]; then role=exit; ep=192.0.2.$i; else role=peer; ep=-; fi
    echo "10.222.0.$i member-$i $ep $role" >>"$d/map"
    i=$((i+1))
done
"$m" --home "$d/admin" sign "$d/net" --map "$d/map" "$d"/*.card
"$m" verify "$d/net"
i=1
while [ "$i" -le 100 ]; do
    "$m" --home "$d/h$i" enroll "$d/net"
    i=$((i+1))
done
"$m" --home "$d/h100" peers --json >"$d/out"
python3 - "$d/out" <<'PY'
import json,sys
data=json.load(open(sys.argv[1]))
assert data["format"]==5
nodes=data["members"]
assert len(nodes)==len({n["id"] for n in nodes})==100
assert sum(n["exit"] for n in nodes)==50
assert [n["name"] for n in nodes if n["self"]]==["member-100"]
PY
if "$m" --home "$d/h100" connect --exit-node 10.222.0.70 2>"$d/error"; then exit 1; fi
grep -q 'select another signed exit' "$d/error"
if "$m" --home "$d/h100" enroll-exit "$d/net"; then exit 1; fi
"$m" --home "$d/h1" enroll-exit "$d/net"
python3 - "$d/net/members.pq" <<'PYTHON'
import sys,pathlib
p=pathlib.Path(sys.argv[1])
s=p.read_bytes()
p.write_bytes(s.replace(b'member-100',b'member-999'))
PYTHON
if "$m" verify "$d/net"; then exit 1; fi
printf X >>"$d/net/members.pq"
if "$m" verify "$d/net"; then exit 1; fi
