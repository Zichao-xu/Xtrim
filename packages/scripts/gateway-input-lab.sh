#!/bin/sh
# Check that `xtrim gateway on` lets members reach every address of the signed
# subnet, the router's own included, and nothing else on the router; that the
# rules follow the roster; and that `gateway off` restores the ruleset. Uses
# the real fw4 of an extracted OpenWrt rootfs (matching the guest CPU) in
# network namespaces; needs iproute2, python3 and curl.
# Disposable Linux guest only, as root: sh gateway-input-lab.sh ROOTFS_DIR
# Topology: cli (members 10.77.0.2 and 10.77.0.3) --axis0-- rt --lan0-- lanhost 192.168.1.10
#                                                             rt --wan0-- wanc 203.0.113.9
set -u
R=$1; GW=${2:-$(dirname "$0")/../openwrt/gateway}
fail=0
ok()  { echo "PASS $*"; }
bad() { echo "FAIL $*"; fail=1; }
cleanup() {
    for p in $(cat /tmp/gwlab.pids 2>/dev/null); do kill "$p" 2>/dev/null; done
    rm -f /tmp/gwlab.pids
    for n in rt cli lanhost wanc; do ip netns del $n 2>/dev/null; done
    umount "$R/proc" "$R/tmp" "$R/sys" 2>/dev/null
}
cleanup
trap cleanup EXIT
for n in rt cli lanhost wanc; do ip netns add $n; ip -n $n link set lo up; done
ip link add axis0 netns rt type veth peer name m0 netns cli
ip link add lan0 netns rt type veth peer name e0 netns lanhost
ip link add wan0 netns rt type veth peer name w0 netns wanc
ip -n rt addr add 10.77.0.1/24 dev axis0
ip -n rt addr add 192.168.1.1/24 dev lan0
ip -n rt addr add 192.168.2.1/24 dev lan0 # another network of the router
ip -n rt addr add 203.0.113.1/24 dev wan0
ip -n cli addr add 10.77.0.2/24 dev m0; ip -n cli addr add 10.77.0.3/24 dev m0
ip -n lanhost addr add 192.168.1.10/24 dev e0
ip -n wanc addr add 203.0.113.9/24 dev w0
for l in "rt axis0" "rt lan0" "rt wan0" "cli m0" "lanhost e0" "wanc w0"; do set -- $l; ip -n $1 link set $2 up; done
ip -n cli route add 192.168.0.0/16 via 10.77.0.1
ip -n lanhost route add default via 192.168.1.1
ip netns exec rt sysctl -qw net.ipv4.ip_forward=1
# IPv6 on every side: members have addresses, the roles stay IPv4.
ip netns exec rt sysctl -qw net.ipv6.conf.all.forwarding=1
six() { ip -n $1 addr add $2/64 dev $3 nodad; }
six rt fd77::1 axis0; six cli fd77::2 m0; six rt fd01::1 lan0; six lanhost fd01::10 e0; six rt 2001:db8::1 wan0; six wanc 2001:db8::9 w0
# The tunnel has no neighbor discovery, which the zone would refuse on this stand-in.
mac() { ip -n $1 -o link show $2 | sed 's/.*ether \([^ ]*\).*/\1/'; }
ip -n cli neigh add fd77::1 lladdr "$(mac rt axis0)" dev m0; ip -n rt neigh add fd77::2 lladdr "$(mac cli m0)" dev axis0
ip -n cli -6 route add default via fd77::1; ip -n lanhost -6 route add default via fd01::1
# Services: the router dashboard on every router address (like uhttpd), another router service, a LAN host.
srv() { ip netns exec $1 python3 -m http.server --bind $2 $3 >/dev/null 2>&1 & echo $! >>/tmp/gwlab.pids; }
srv rt 0.0.0.0 80; srv rt 0.0.0.0 8022; srv lanhost 192.168.1.10 80
srv lanhost fd01::10 80; ip -n wanc addr add 2001:db8:9::1/128 dev lo; srv wanc :: 80; srv rt fd01::1 8022
# OpenWrt userspace: chroot inside the router namespace (no procd, netifd or ubusd).
mount -t proc proc "$R/proc"; mount -t tmpfs tmpfs "$R/tmp"; mount -t sysfs sysfs "$R/sys"
mkdir -p "$R/tmp/run/ubus" "$R/tmp/lock" "$R/tmp/state"
in_rt() { ip netns exec rt chroot "$R" /bin/sh -c "$*"; }
# Stock firewall config; zones by device because no netifd runs here.
[ -f "$R/etc/config/firewall.stock" ] || cp "$R/etc/config/firewall" "$R/etc/config/firewall.stock"
cp "$R/etc/config/firewall.stock" "$R/etc/config/firewall"; rm -f "$R/etc/xtrim/managed"
in_rt "uci add_list firewall.@zone[0].device=lan0; uci add_list firewall.@zone[1].device=wan0; uci commit firewall && fw4 start" || bad "fw4 start"
# Stub the signed member list and the service: router 10.77.0.1, no exit role, subnet from a file.
mkdir -p "$R/usr/lib/xtrim" "$R/etc/xtrim"
cp "$GW" "$R/usr/lib/xtrim/gateway"; chmod 755 "$R/usr/lib/xtrim/gateway"
printf '#!/bin/sh\necho "10.77.0.1 self rt $(cat /etc/xtrim/role) $(cat /etc/xtrim/subnet) id fd77::1"\n' >"$R/usr/lib/xtrim/xtrim"
printf '#!/bin/sh\nexit 0\n' >"$R/etc/init.d/xtrim"
chmod 755 "$R/usr/lib/xtrim/xtrim" "$R/etc/init.d/xtrim"
echo signed >"$R/etc/xtrim/network"
# A reload keeps the empty, unreferenced chains of a removed zone; they decide nothing.
ruleset() { in_rt "nft -s list ruleset" | python3 -c 'import re,sys; print(re.sub(r"\tchain \S+ \{\n\t\}\n|(?m:^\n)", "", sys.stdin.read()))'; }
role() { echo "$1" >"$R/etc/xtrim/subnet"; echo "${2:-peer}" >"$R/etc/xtrim/role"; }
role 192.168.1.0/24
ruleset >/tmp/gwlab.before
in_rt "/usr/lib/xtrim/gateway on" >/tmp/gwlab.on || bad "gateway on"
if grep -q 'every address on 192.168.1.0/24, this router included' /tmp/gwlab.on; then ok "gateway on says what it opens"; else bad "gateway on message"; fi
# curl exit: 0 reached, 7 refused (REJECT answers with a reset), 28 timeout
probe() { # NS SRC URL -> exit code
    if [ "$2" = - ]; then ip netns exec $1 curl -s -m 3 -o /dev/null "$3"
    else ip netns exec $1 curl -s -m 3 --interface "$2" -o /dev/null "$3"; fi
    echo $?
}
expect() { # WANT NS SRC URL LABEL
    got=$(probe "$2" "$3" "$4")
    if [ "$got" = "$1" ]; then ok "$5 (curl $got)"; else bad "$5: want curl $1, got $got"; fi
}
closed() { # never open, whatever the subnet
    expect 7 cli 10.77.0.2 http://10.77.0.1/ "$1: router member address refused"
    expect 7 cli fd77::2 "http://[fd01::10]/" "$1: LAN host over IPv6 refused"
    expect 7 cli fd77::2 "http://[fd01::1]:8022/" "$1: router over IPv6 refused"
    [ -n "${wan6:-}" ] || expect 7 cli fd77::2 "http://[2001:db8::9]/" "$1: WAN over IPv6 refused"
    expect 7 wanc - http://203.0.113.1/ "$1: WAN client -> router refused"
    expect 7 wanc - http://203.0.113.1:8022/ "$1: WAN client -> other router service refused"
}
echo "== signed subnet 192.168.1.0/24"
for m in 10.77.0.2 10.77.0.3; do
    expect 0 cli $m http://192.168.1.10/ "member $m -> LAN host (FORWARD)"
    expect 0 cli $m http://192.168.1.1/ "member $m -> router dashboard (INPUT)"
    expect 0 cli $m http://192.168.1.1:8022/ "member $m -> other router service"
done
expect 7 cli 10.77.0.2 http://192.168.2.1/ "router address outside the subnet refused"
closed subnet
echo "== the roster moves the subnet; a service start applies it"
role 192.168.2.0/24
in_rt "/usr/lib/xtrim/gateway sync" || bad "gateway sync"
expect 0 cli 10.77.0.2 http://192.168.2.1/ "moved: router address in the new subnet"
expect 7 cli 10.77.0.2 http://192.168.1.1/ "moved: router address in the old subnet refused"
closed moved
echo "== the roster withdraws the subnet"
role -
in_rt "/usr/lib/xtrim/gateway sync" || bad "gateway sync"
for u in 192.168.1.10 192.168.1.1 192.168.2.1; do
    expect 7 cli 10.77.0.2 http://$u/ "withdrawn: $u refused"
done
closed withdrawn
echo "== an exit without an IPv6 uplink is IPv4 only"
role - exit
in_rt "/usr/lib/xtrim/gateway sync" || bad "gateway sync"
closed exit
[ ! -e "$R/etc/xtrim/exit6" ] && ok "IPv6 is not offered" || bad "exit6 without an uplink"
echo "== an IPv6 uplink for delegated sources only, as netifd installs it"
ip -n rt -6 route add default from 2001:db8:1::/60 via 2001:db8::9 dev wan0
in_rt "/usr/lib/xtrim/gateway uplink" || bad "gateway uplink"
wan6=1
expect 0 cli fd77::2 "http://[2001:db8:9::1]/" "exit6: internet over IPv6 (translated: that host has no route back)"
closed exit6
[ "$(cat "$R/etc/xtrim/exit6")" = "dev wan0 via 2001:db8::9" ] && ok "IPv6 is offered" || bad "exit6 file"
echo "== the uplink flaps between two events"
ip -n rt -6 route del default table 421
in_rt "/usr/lib/xtrim/gateway uplink" || bad "gateway uplink"
expect 0 cli fd77::2 "http://[2001:db8:9::1]/" "flap: internet over IPv6 again"
echo "== the uplink goes away"
ip -n rt -6 route del default from 2001:db8:1::/60 via 2001:db8::9 dev wan0
in_rt "/usr/lib/xtrim/gateway uplink" || bad "gateway uplink"
wan6=
closed "uplink lost"
[ ! -e "$R/etc/xtrim/exit6" ] && [ -z "$(ip -n rt -6 rule | grep axis0)$(ip -n rt -6 route show table 421 2>/dev/null)" ] && ok "offer and route withdrawn" || bad "IPv6 left behind"
echo "== gateway off"
role 192.168.1.0/24
in_rt "/usr/lib/xtrim/gateway sync" || bad "gateway sync"
in_rt "/usr/lib/xtrim/gateway off" || bad "gateway off"
ruleset >/tmp/gwlab.after
if cmp -s /tmp/gwlab.before /tmp/gwlab.after; then ok "rules identical to before gateway on"; else bad "ruleset differs"; diff /tmp/gwlab.before /tmp/gwlab.after | head -20; fi
[ $fail = 0 ] && echo "ALL PASS" || echo "SOME FAILED"
exit $fail
