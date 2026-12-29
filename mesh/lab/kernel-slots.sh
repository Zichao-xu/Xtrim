#!/bin/bash
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Run as root in a disposable Linux kmod build directory with axis loaded.
# Two independent namespaces, one tunnel interface per end, distinct
# inner sources, destinations, indices and keypairs for every slot.
set -eu
n=$(awk '/^#define AXIS_KIF_PEERS / {print $3}' build/axis_kif.h)
a=axis-left-$$ b=axis-right-$$
ip netns add "$a"
trap 'ip netns del "$a"' EXIT
ip netns add "$b"
trap 'ip netns del "$b"; ip netns del "$a"' EXIT
ip link add va netns "$a" type veth peer vb netns "$b"
ip -n "$a" addr add 192.0.2.1/30 dev va
ip -n "$b" addr add 192.0.2.2/30 dev vb
ip -n "$a" link set va up
ip -n "$b" link set vb up
for side in "$a" "$b"; do
    ip -n "$side" link set lo up
    ip -n "$side" link add axis0 type axis
    ip netns exec "$side" ./axis-kctl axis0 port 51001
    ip -n "$side" link set axis0 up
done
random_key() { od -An -N32 -tx1 /dev/urandom | tr -d ' \n'; }
for ((i=0;i<n;i++)); do
    x=10.77.1.$((i+1)) y=10.77.2.$((i+1))
    ip -n "$a" addr add "$x" peer "$y" dev axis0
    ip -n "$b" addr add "$y" peer "$x" dev axis0
    left=$(random_key) right=$(random_key)
    ip netns exec "$a" ./axis-kctl axis0 peer "$i" tx "$left" rx "$right" lidx "$((2*i+1))" ridx "$((2*i+2))" ep 192.0.2.2:51001 aip "$y/32"
    ip netns exec "$b" ./axis-kctl axis0 peer "$i" tx "$right" rx "$left" lidx "$((2*i+2))" ridx "$((2*i+1))" ep 192.0.2.1:51001 aip "$x/32"
done
if ip netns exec "$a" ./axis-kctl axis0 show "$n" 2>/dev/null; then exit 1; fi
for ((i=0;i<n;i++)); do
    x=10.77.1.$((i+1)) y=10.77.2.$((i+1))
    ip netns exec "$a" ping -n -q -c1 -W2 -I "$x" "$y" >/dev/null
    ip netns exec "$b" ping -n -q -c1 -W2 -I "$y" "$x" >/dev/null
    for side in "$a" "$b"; do
        ip netns exec "$side" ./axis-kctl axis0 show "$i" | grep -q 'rx_data=2$'
    done
done
echo "Both directions and kernel counters verified for $n remote slots"
