#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Run as root in a disposable Linux guest with no external routes in either namespace.
set -eu
xtrim=$1
flow=$2
d=$(mktemp -d)
a=axis-a-$$
b=axis-b-$$
c=axis-c-$$
cleanup() {
    for ns in "$a" "$b" "$c"; do
        ip netns pids "$ns" | xargs -r kill -KILL || :
        ip netns del "$ns" || :
    done
    rm -rf "$d"
}
trap cleanup EXIT
ip netns add "$a"
ip netns add "$b"
ip netns add "$c"
ip link add dev va$$ netns "$a" type veth peer name vb$$ netns "$b"
for ns in "$a" "$b"; do ip -n "$ns" link set lo up; done
ip -n "$a" addr add 192.168.91.1/24 dev va$$
ip -n "$b" addr add 192.168.91.2/24 dev vb$$
ip -n "$a" link set va$$ up
ip -n "$b" link set vb$$ up
mkdir -m700 "$d/b"
admin() { echo fixture | ip netns exec "$a" "$xtrim" mesh --home "$d/a" "$@"; }
if echo invalid | ip netns exec "$b" "$flow" "$d/b"; then exit 1; fi
test ! -e "$d/b/network"
admin create "$d/initial" >/dev/null
admin invite 45 >"$d/invitation" &
issuer=$!
wait_for() {
    for i in $(seq 1 200); do
        if tail -n "+${3:-1}" "$2" 2>/dev/null | grep -q "$1"; then return; fi
        sleep .1
    done
    cat "$d"/peer*.log >&2
    exit 1
}
wait_for '^415849' "$d/invitation"
connect() {
    : >"$d/peer-b.log"
    ip netns exec "$b" "$flow" "$d/b" ${choice:+"$choice"} <"$1" >>"$d/peer-b.log" 2>&1 &
    member=$!
    configure
}
configure() {
    wait_for '^routes ' "$d/peer-b.log"
    set -- $(grep '^routes ' "$d/peer-b.log" | head -1)
    phone=$2
    host=$3
    ip -n "$b" addr add "$phone/32" dev flow0
    ip -n "$b" link set flow0 mtu 1420 up
    ip -n "$b" route add "$host/32" dev flow0
}
connect "$d/invitation"
wait "$issuer"
ip netns exec "$a" unshare --uts sh -c 'hostname edge-one; exec "$@"' sh "$xtrim" mesh --home "$d/a" connect >"$d/peer-a.log" 2>&1 &
gateway_pid=$!
traffic() {
    wait_for '^verified ' "$d/peer-b.log"
    ip netns exec "$b" ping -q -c 5 -i .2 -W 1 -s 1392 "$host" | grep ' 0% packet loss'
    ip netns exec "$a" ping -q -c 5 -i .2 -W 1 "$phone" | grep ' 0% packet loss'
}
traffic
wait_for '^hostname edge-one$' "$d/peer-b.log"
nsenter -t "$gateway_pid" -u hostname edge-two
wait_for '^hostname edge-two$' "$d/peer-b.log"
echo 'automatic hostname and live rename passed'
# Old, still valid encrypted traffic must not keep a stale member
# reported as connected. Leave the outer paths and pings untouched.
snapshot() {
    mark=$(wc -l <"$d/peer-b.log")
    wait_for "^connection $1 " "$d/peer-b.log" "$((mark+1))"
    row=$(tail -n "+$((mark+1))" "$d/peer-b.log" | grep "^connection $1 " | head -1)
    echo "$row"
    test "$row" = "connection $1 $2 $3"
}
snapshot direct 1 connected
notice() {
    ip netns exec "$a" iptables "$1" OUTPUT -d "$phone" -p udp --sport 42420 --dport 42420 -j DROP
}
notice -I
snapshot recovering 0 searching
traffic
snapshot recovering 0 searching
notice -D
snapshot direct 1 connected
ip -n "$b" addr del 192.168.91.2/24 dev vb$$
snapshot unknown 0 no-uplink
ip -n "$b" addr add 192.168.91.2/24 dev vb$$
snapshot direct 1 connected
traffic
echo 'Mobile connection status follows member notices and network availability'
# Reproduce a one-way 500 ms Wi-Fi delay, longer than one 350 ms probe.
# The outer network drops no packets. Require continuous inner delivery.
ip netns exec "$a" tc qdisc add dev va$$ root netem delay 500ms
ip netns exec "$a" ping -q -c 32 -i .25 -W 2 "$phone" >"$d/delayed.log" || :
cat "$d/delayed.log"
grep -q ' 0% packet loss' "$d/delayed.log"
ip netns exec "$a" tc qdisc del dev va$$ root
: >"$d/peer-b.log"
kill -USR1 "$member"
configure
traffic
kill -KILL "$member"
wait "$member" 2>/dev/null || :
connect /dev/null
traffic
# An isolated third network has no path to the phone except through the exit.
ip link add dev vx$$ netns "$a" type veth peer name vy$$ netns "$c"
ip -n "$a" addr add 172.28.40.1/24 dev vx$$
ip -n "$c" addr add 172.28.40.2/24 dev vy$$
ip -n "$a" link set vx$$ up
ip -n "$c" link set vy$$ up
ip -n "$c" route add "$phone/32" via 172.28.40.1
ip netns exec "$a" sysctl -qw net.ipv4.ip_forward=1
probe() { ip netns exec "$b" ping -q -c 3 -i .2 -W 1 172.28.40.2; }
# The signed subnet needs no exit. It is left alone while the phone is on that network.
ip -n "$a" addr add 192.168.77.1/24 dev vx$$
ip -n "$c" addr add 192.168.77.2/24 dev vy$$
subnet=192.168.77.0/24
lan() { ip netns exec "$b" ping -q -c 3 -i .2 -W 1 -I "$phone" 192.168.77.2; }
last() { grep '^routes ' "$d/peer-b.log" | tail -1 | grep -q " $1=$subnet"; }
moved() { for i in $(seq 1 100); do if last "$1"; then return; fi; sleep .1; done; cat "$d/peer-b.log" >&2; exit 1; }
ip -n "$b" route add "$subnet" dev flow0
if lan; then exit 1; fi
admin set-subnet "$host" "$subnet"
moved subnet
lan | grep ' 0% packet loss'
if probe; then exit 1; fi
ip -n "$b" link add home type dummy
ip -n "$b" addr add 192.168.77.50/24 dev home
ip -n "$b" link set home up
moved local
ip -n "$b" link del home
moved subnet
lan | grep ' 0% packet loss'
echo 'subnet without an exit, home and away passed'
ip -n "$b" route add default dev flow0
if probe; then exit 1; fi
admin set-exit "$host" 172.28.50.1
wait_for '^exit ' "$d/peer-b.log"
choice=$(awk '/^exit /{print $2;exit}' "$d/peer-b.log")
if probe; then exit 1; fi
kill -KILL "$member"
wait "$member" 2>/dev/null || :
connect /dev/null
wait_for "dns=$host" "$d/peer-b.log"
ip -n "$b" route add default dev flow0
ip -n "$b" route add "$subnet" dev flow0
traffic
probe | grep ' 0% packet loss'
lan | grep ' 0% packet loss'
# Move to a different private link. Only the signed exit address remains reachable.
ip -n "$a" addr add 172.28.50.1/24 dev va$$
ip -n "$b" addr add 172.28.50.2/24 dev vb$$
ip netns exec "$b" iptables -I OUTPUT -d 255.255.255.255 -j DROP
ip netns exec "$a" iptables -I OUTPUT -d 255.255.255.255 -j DROP
ip netns exec "$b" iptables -I OUTPUT -o flow0 -p udp --sport 42421
ip -n "$b" addr del 192.168.91.2/24 dev vb$$
ip -n "$a" addr del 192.168.91.1/24 dev va$$
start=$(date +%s)
# Stay below the old 15-second lease. Each missed ping costs one second.
for i in $(seq 1 10); do
    if ip netns exec "$b" ping -q -c 1 -W 1 172.28.40.2 >/dev/null; then break; fi
done
elapsed=$(($(date +%s)-start))
outer=$(ip netns exec "$b" iptables -nvxL OUTPUT | awk '/spt:42421/{print $1}')
echo "handover seconds: $elapsed, outer packets on default tunnel: $outer"
test "$elapsed" -lt 15
# At most a cadence of stale probes plus the test pings, never a feedback loop.
test "$outer" -le 64
probe | grep ' 0% packet loss'
# A lost UDP path must not disconnect a selected private gateway.
# Require fresh evidence after each cut, even if the log has an older match.
start_line=$(wc -l <"$d/peer-b.log")
ip netns exec "$b" iptables -I OUTPUT -p udp --dport 42100 -j DROP
ip netns exec "$b" iptables -I INPUT -p udp --sport 42421 -j DROP
ip netns exec "$b" iptables -I OUTPUT -p udp --dport 42421 -j DROP
wait_for 'TCP direct' "$d/peer-b.log" "$((start_line+1))"
probe | grep ' 0% packet loss'
echo 'Direct TCP to selected exit after both UDP directions were lost'
# Block both transports. Traffic must pause without switching to the
# static engine port, another gateway or the physical default route.
start_line=$(wc -l <"$d/peer-b.log")
ip netns exec "$b" iptables -I INPUT -p tcp --sport 42421 -j DROP
ip netns exec "$b" iptables -I OUTPUT -p tcp --dport 42421 -j DROP
wait_for '^waiting [0-9][0-9]* unknown$' "$d/peer-b.log" "$((start_line+1))"
before=$(awk '/^waiting /{t=$2}END{print t}' "$d/peer-b.log")
ip netns exec "$b" ping -q -s 1200 -c 32 -i .025 -W 1 172.28.40.2 >/dev/null && exit 1
leaked=$(ip netns exec "$b" iptables -nvxL OUTPUT | awk '/dpt:42100/{print $1}')
echo "static port packets during outage: $leaked"
test "$leaked" = 0
after=$(awk '/^waiting /{t=$2}END{print t}' "$d/peer-b.log")
test -n "$before" && test "$before" = "$after" || exit 1
echo 'dashboard transmission paused while offline'
ip netns exec "$b" iptables -D INPUT -p udp --sport 42421 -j DROP
ip netns exec "$b" iptables -D OUTPUT -p udp --dport 42421 -j DROP
ip netns exec "$b" iptables -D INPUT -p tcp --sport 42421 -j DROP
ip netns exec "$b" iptables -D OUTPUT -p tcp --dport 42421 -j DROP
ip netns exec "$b" iptables -D OUTPUT -p udp --dport 42100 -j DROP
for i in $(seq 1 20); do
    if ip netns exec "$b" ping -q -c 1 -W 1 172.28.40.2 >/dev/null; then break; fi
done
probe | grep ' 0% packet loss'
admin set-exit "$host" off
wait_for "dns=$phone" "$d/peer-b.log"
if probe; then exit 1; fi
lan | grep ' 0% packet loss'
admin set-subnet "$host" off
for i in $(seq 1 50); do last subnet || break; sleep .1; done
if last subnet || lan; then exit 1; fi
traffic
echo 'exit permission, opt-in, forwarding and live withdrawal passed'
admin revoke "$phone" >/dev/null
sleep 2
if ip netns exec "$b" ping -q -c 3 -W 1 "$host"; then exit 1; fi
echo 'revoked peer blocked'
