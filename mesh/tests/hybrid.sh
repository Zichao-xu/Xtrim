#!/bin/bash
# Run as root in a disposable Linux VM, with the Mesh binary and matching module.
set -euo pipefail
m=$(realpath "$1")
ko=$(realpath "$2")
[[ ! -d /sys/module/axis && -z $(ip netns list) ]]
d=$(mktemp -d)
cd "$d"
pids=()
stop() {
    for pid in "${pids[@]}"; do kill "$pid" 2>/dev/null || true; wait "$pid" || true; done
    pids=()
}
cleanup() {
    set +e
    stop
    cat ./*.log
    for i in 1 2; do ip netns del mh$i; done
    if [[ -d /sys/module/axis ]]; then rmmod axis; fi
    rm -rf "$d"
}
trap cleanup EXIT
mkdir -p /run/axis
for i in 1 2; do
    ip netns add mh$i
    ip -n mh$i link set lo up
    "$m" --home h$i init 10.77.0.$i >$i.card
done
ip link add v1 netns mh1 type veth peer v2 netns mh2
echo fixture | "$m" --home admin sign net 1.card 2.card
for i in 1 2; do
    ip -n mh$i addr add 192.0.2.$i/24 dev v$i
    ip -n mh$i link set v$i up
done
start() {
    for i in 1 2; do
        local args=(connect net)
        if [[ $1 = group ]]; then args=(connect group); elif [[ $i = 1 ]]; then args+=(--via 192.0.2.2); fi
        if [[ $1 = offline && $i = 1 ]]; then args+=(--seed 10.77.0.2@192.0.2.2); fi
        if [[ $1 = lan ]]; then args=(up v$i net); fi
        ip netns exec mh$i sh -c 'mount -t tmpfs tmpfs /run/axis && exec "$@"' sh "$m" --home h$i "${args[@]}" >"$1-$i.log" 2>&1 &
        pids+=($!)
    done
}
check() {
    for i in 1 2; do
        kill -0 "${pids[i-1]}"
        ip netns exec mh$i ping -c 1 -w 10 10.77.0.$((3-i)) >/dev/null
        ip netns exec mh$i ping -c 5 -i .1 -W 1 10.77.0.$((3-i)) | grep '5 received'
    done
}
start missing
sleep 1
check
stop
modprobe udp_tunnel
modprobe ip6_udp_tunnel
insmod "$ko"
# The peer listens for ordinary tunnel traffic only. A failed seed
# connection must not hide the explicit direct address.
start offline
sleep 2
check
stop
for mode in direct lan; do
    start "$mode"
    sleep 2
    check
    for i in 1 2; do grep 'on the kernel data path' "$mode-$i.log"; done
    ip -n mh1 link del axis0
    sleep 3
    check
    grep 'reconnecting in userspace' "$mode-1.log"
    ip -n mh1 tuntap show | grep axis0
    stop
done
# Retain the whole signed group even with the driver present.
for i in {1..100}; do
    if (( i > 2 )); then "$m" --home h$i init 10.77.0.$i >$i.card; fi
    echo "10.77.0.$i member-$i 192.0.2.$i peer" >>map
done
echo fixture | "$m" --home admin sign group --map map --version 2 ./*.card
start group
for i in 1 2; do
    timeout 20 bash -c 'until grep -q "100 members" "$1"; do sleep .2; done' sh "group-$i.log"
    ip -n mh$i tuntap show | grep axis0
done
check
