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
echo fixture | "$m" --home "$d/admin" sign "$d/net" --map "$d/map" "$d"/*.card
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

# Cross the original managed directory limit without changing format 5.
echo fixture | "$m" --home "$d/root" create "$d/base"
"$m" --home "$d/new" init 10.222.0.101 >"$d/101.card"
echo fixture | "$m" --home "$d/root" sign "$d/expanded" --previous "$d/base" "$d"/*.card
"$m" verify "$d/expanded"
"$m" --home "$d/new" enroll "$d/expanded"
"$m" --home "$d/new" peers --json >"$d/large"
python3 - "$d" <<'PY'
import json, pathlib, sys
root = pathlib.Path(sys.argv[1])
data = json.loads((root/"large").read_text())
assert data["format"] == 7
nodes = data["members"]
assert len(nodes) == len({n["ip"] for n in nodes}) == len({n["id"] for n in nodes}) == 101
assert sum(n["self"] for n in nodes) == 1
print("Directory bytes for 1 and 101 members", *( (root/n/"members.pq").stat().st_size for n in ("base","expanded")))
PY
"$m" --home "$d/extra" init 10.222.0.102 >"$d/102.card"
if echo fixture | "$m" --home "$d/root" sign "$d/overflow" --previous "$d/base" "$d"/*.card 2>"$d/error"; then exit 1; fi
grep -q 'too many cards' "$d/error"
