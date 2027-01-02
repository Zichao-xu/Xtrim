#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Phones start a network and invite each other, without a computer. Run as root in a disposable
# Linux guest: sh invite.sh XTRIM FLOW_TEST [CASE]. Cases have their own networks and may run at once.
set -eu
xtrim=$1
flow=$2
if [ $# -lt 3 ]; then
    jobs=
    for case in phones withdrawn expired retry computer; do
        sh "$0" "$xtrim" "$flow" "$case" >"/tmp/invite-$case.log" 2>&1 &
        jobs="$jobs $case:$!"
    done
    failed=0
    for job in $jobs; do
        if wait "${job#*:}"; then echo "${job%:*} passed"; else failed=1; echo "${job%:*} FAILED"; cat "/tmp/invite-${job%:*}.log"; fi
    done
    exit "$failed"
fi
d=$(mktemp -d)
id=$$
cleanup() {
    for n in 1 2 3; do
        ip netns pids "p$n-$id" 2>/dev/null | xargs -r kill -KILL || :
        ip netns del "p$n-$id" 2>/dev/null || :
    done
    ip netns del "lan-$id" || :
    rm -rf "$d"
}
trap cleanup EXIT
ip netns add "lan-$id"
ip -n "lan-$id" link add lan type bridge
ip -n "lan-$id" link set lan up
for n in 1 2 3; do
    ip netns add "p$n-$id"
    ip -n "lan-$id" link add "to$n" type veth peer name wifi netns "p$n-$id"
    ip -n "lan-$id" link set "to$n" master lan up
    ip -n "p$n-$id" link set lo up
    ip -n "p$n-$id" addr add "192.168.91.$n/24" brd + dev wifi
    ip -n "p$n-$id" link set wifi up
    mkdir -m700 "$d/$n"
done
# In the background call ip directly: a signal must reach the engine, not a shell around it.
on() { n=$1; shift; ip netns exec "p$n-$id" "$@"; }
wait_for() { # PATTERN FILE [SECONDS]
    for i in $(seq 1 $((${3:-20} * 10))); do
        if grep -q "$1" "$2" 2>/dev/null; then return; fi
        sleep .1
    done
    echo "no '$1' in $2" >&2
    tail -n 20 "$d"/*.log >&2
    exit 1
}
# phone N TICKET-FILE [found]: what the operating system does for the VPN is done here
phone() {
    n=$1
    ip netns exec "p$n-$id" "$flow" "$d/$n" ${3:-} <"$2" >"$d/phone$n.log" 2>&1 &
    eval "engine$n=\$!"
    wait_for '^routes ' "$d/phone$n.log"
    set -- $(grep '^routes ' "$d/phone$n.log" | head -1)
    eval "ip$n=$2"
    ip -n "p$n-$id" addr add "$2/32" dev flow0
    ip -n "p$n-$id" link set flow0 mtu 1420 up
}
route() { ip -n "p$1-$id" route replace "$2/32" dev flow0; }
offer() { # N SECONDS...: an invitation from phone N
    n=$1
    shift
    ip netns exec "p$n-$id" "$flow" invite "$d/$n" "$@" >"$d/offer.log" 2>&1 &
    issuer=$!
    ticket 1
}
ticket() { # K: wait for the Kth
    for i in $(seq 1 200); do
        if [ "$(grep -c '^415849' "$d/offer.log")" -ge "$1" ]; then
            grep '^415849' "$d/offer.log" | sed -n "$1p" >"$d/ticket$1"
            return
        fi
        sleep .1
    done
    cat "$d"/*.log >&2
    exit 1
}
reach() { on "$1" ping -q -c 5 -i .2 -W 1 -s 1392 "$2" | grep ' 0% packet loss'; }
refused() { # N TICKET: the invitation must not admit anyone
    if on "$1" timeout 30 "$flow" "$d/$1" <"$2" >"$d/refused.log" 2>&1; then exit 1; fi
    test ! -e "$d/$1/network"
}
joined() { # the third device and both phones, everyone reaches everyone
    route 1 "$ip2"
    route 2 "$ip1"
    wait_for '^verified ' "$d/phone2.log"
    wait_for '^verified ' "$d/phone1.log"
    reach 1 "$ip2"
    reach 2 "$ip1"
}
phone 1 /dev/null found
test -f "$d/1/admin.vault" && test "$(head -c 7 "$d/1/admin.vault")" = AXVLT02

case $3 in
phones)
    offer 1 60
    phone 2 "$d/ticket1"
    wait_for '^invitation joined' "$d/offer.log"
    wait "$issuer"
    joined
    refused 3 "$d/ticket1" # used once already
    # Inviting must not hold up the traffic of the network that exists.
    on 1 ping -c 200 -i .05 -W 1 "$ip2" >"$d/steady" &
    steady=$!
    offer 1 60
    phone 3 "$d/ticket1"
    wait_for '^invitation joined' "$d/offer.log"
    wait "$steady"
    grep ' 0% packet loss' "$d/steady"
    route 1 "$ip3"; route 2 "$ip3"; route 3 "$ip1"; route 3 "$ip2"
    wait_for "^routes .* $ip3" "$d/phone2.log"
    wait_for '^verified ' "$d/phone3.log"
    for i in 1 2 3 4 5 6 7 8 9 10; do on 2 ping -q -c 1 -W 1 "$ip3" >/dev/null && break; done
    reach 1 "$ip3"
    reach 2 "$ip3"
    # The founder comes back as itself, without the founder's key.
    kill -USR1 "$engine1"
    wait_for '^routes ' "$d/phone1.log"
    before=$ip1
    kill -KILL "$engine1"
    phone 1 /dev/null
    test "$before" = "$ip1"
    route 1 "$ip2"
    wait_for '^verified ' "$d/phone1.log"
    reach 1 "$ip2"
    ;;
withdrawn)
    offer 1 60 60 # the same process must be able to offer again
    kill -USR1 "$issuer"
    wait_for '^invitation withdrawn' "$d/offer.log"
    ticket 2
    refused 2 "$d/ticket1"
    phone 2 "$d/ticket2"
    wait_for '^invitation joined' "$d/offer.log"
    joined
    ;;
expired)
    offer 1 5 60
    wait_for '^invitation expired' "$d/offer.log"
    ticket 2
    refused 2 "$d/ticket1"
    phone 2 "$d/ticket2"
    wait_for '^invitation joined' "$d/offer.log"
    joined
    ;;
retry)
    offer 1 60
    phone 2 "$d/ticket1"
    wait_for '^invitation joined' "$d/offer.log"
    first=$ip2
    # The reply got lost: phone 1 knows phone 2, which kept only its own key.
    kill -KILL "$engine2"
    rm "$d/2/network"
    offer 1 60
    phone 2 "$d/ticket1"
    wait_for '^invitation joined' "$d/offer.log"
    test "$first" = "$ip2"
    joined
    ;;
computer)
    offer 1 60
    on 2 "$xtrim" mesh --home "$d/2" accept <"$d/ticket1" >"$d/accept.log" 2>&1
    wait_for '^invitation joined' "$d/offer.log"
    ip2=$(sed -n 's/^Joined as \([0-9.]*\)\..*/\1/p' "$d/accept.log")
    on 2 "$xtrim" mesh --home "$d/2" connect >"$d/computer.log" 2>&1 &
    route 1 "$ip2"
    wait_for '^verified ' "$d/phone1.log"
    reach 1 "$ip2"
    reach 2 "$ip1"
    ;;
*) exit 2 ;;
esac
echo ok
