#!/bin/bash
# Disposable Linux guest, as root, with matching axis module loaded.
# One shared signed directory. Isolated bridge ports form a star.
set -eu
bin=$(realpath "$1")
ctl=$(realpath "$2")
d=$(mktemp -d)
cd "$d"
prefix=ams$$
n=101
names=()
pids=()
cleanup() {
    for pid in "${pids[@]}"; do kill "$pid" 2>/dev/null || :; done
    wait || :
    for ns in "${names[@]}"; do ip netns del "$ns"; done
    rm -r "$d"
}
trap cleanup EXIT
ip netns add "$prefix"
names+=("$prefix")
ip -n "$prefix" link add br0 type bridge
ip -n "$prefix" link set br0 up
for ((i=1;i<=n;i++)); do
    ns=$prefix-$i
    ip netns add "$ns"
    names+=("$ns")
    ip -n "$prefix" link add "v$i" type veth peer eth0 netns "$ns"
    ip -n "$prefix" link set "v$i" master br0 up
    if (( i>1 )); then ip netns exec "$prefix" bridge link set dev "v$i" isolated on; fi
    ip -n "$ns" link set lo up
    if ((i==1)); then
        ip -n "$ns" addr add "192.0.2.$i/24" dev eth0
    else
        # Leaves have no route to other isolated ports. Avoid a quadratic
        # ARP broadcast load unrelated to the measured links.
        ip -n "$ns" addr add "192.0.2.$i" peer 192.0.2.1 dev eth0
    fi
    ip -n "$ns" link set eth0 up
    mkdir -m700 "run$i"
    ip netns exec "$ns" "$bin" --home "$d/h$i" init auto >"$i.card"
done
echo fixture | "$bin" --home "$d/admin" create "$d/base" >/dev/null
echo fixture | "$bin" --home "$d/admin" sign "$d/net" --previous "$d/base" ./*.card
for ((i=1;i<=n;i++)); do
    "$bin" --home "$d/h$i" enroll "$d/net"
    ip netns exec "$prefix-$i" unshare -m --propagation private sh -ec \
        'mount --bind "$1" /run/axis; exec "$2" --home "$3" connect' \
        mesh "$d/run$i" "$bin" "$d/h$i" >"$i.log" 2>&1 &
    pids+=("$!")
done
echo "Started $n members"
for ((t=0;t<90;t++)); do
    if [ "$(grep -c 'authenticated pair ready' 1.log)" -ge "$((n-1))" ]; then break; fi
    sleep 1
done
grep -c 'authenticated pair ready' 1.log || :
tail -5 1.log
tail -5 "$n.log"
address() { sed -n 's/^Started .* at \([0-9.]*\)\/32.*/\1/p' "$1.log" | head -1; }
center=$(address 1)
probe() {
    for attempt in 1 2 3; do
        if ip netns exec "$prefix-$1" ping -n -q -c1 -W2 "$2" >/dev/null; then return; fi
    done
    echo "Failed from $1 to $2"
    tail -4 "$1.log"
    failures=$((failures+1))
}
failures=0
for ((i=2;i<=n;i++)); do
    probe 1 "$(address "$i")"
    probe "$i" "$center"
done
# Pair installation order differs from namespace and directory order.
for ((slot=0;slot<n-1;slot++)); do
    stats=$(ip netns exec "$prefix-1" "$ctl" axis0 show "$slot")
    grep -Eq 'rx_data=[1-9][0-9]*$' <<<"$stats" || { echo "Missing counter for $slot"; failures=$((failures+1)); }
done
echo "$failures failed checks"
test "$failures" -eq 0
echo "$n signed clients, all $((n-1)) remote kernel slots verified with two-way traffic"
