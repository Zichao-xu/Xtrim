#!/bin/sh
# Check that `xtrim gateway on` forwards members to LAN hosts while services on
# the router stay rejected, and that the documented per-member exception opens
# one service only. Uses the real fw4 of an extracted OpenWrt rootfs (matching
# the guest CPU) in network namespaces; needs iproute2, python3 and curl.
# Disposable Linux guest only, as root: sh gateway-input-lab.sh ROOTFS_DIR
# Topology: cli (members 10.77.0.2 allowed, 10.77.0.3 not) --axis0-- rt --lan0-- lanhost 192.168.1.10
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
ip -n rt addr add 203.0.113.1/24 dev wan0
ip -n cli addr add 10.77.0.2/24 dev m0; ip -n cli addr add 10.77.0.3/24 dev m0
ip -n lanhost addr add 192.168.1.10/24 dev e0
ip -n wanc addr add 203.0.113.9/24 dev w0
for l in "rt axis0" "rt lan0" "rt wan0" "cli m0" "lanhost e0" "wanc w0"; do set -- $l; ip -n $1 link set $2 up; done
ip -n cli route add 192.168.1.0/24 via 10.77.0.1
ip -n lanhost route add default via 192.168.1.1
ip netns exec rt sysctl -qw net.ipv4.ip_forward=1
# Services: the router dashboard on every router address (like uhttpd), another router service, a LAN host.
srv() { ip netns exec $1 python3 -m http.server --bind $2 $3 >/dev/null 2>&1 & echo $! >>/tmp/gwlab.pids; }
srv rt 0.0.0.0 80; srv rt 0.0.0.0 8022; srv lanhost 192.168.1.10 80
# OpenWrt userspace: chroot inside the router namespace (no procd, netifd or ubusd).
mount -t proc proc "$R/proc"; mount -t tmpfs tmpfs "$R/tmp"; mount -t sysfs sysfs "$R/sys"
mkdir -p "$R/tmp/run/ubus" "$R/tmp/lock" "$R/tmp/state"
in_rt() { ip netns exec rt chroot "$R" /bin/sh -c "$*"; }
# Stock firewall config; zones by device because no netifd runs here.
[ -f "$R/etc/config/firewall.stock" ] || cp "$R/etc/config/firewall" "$R/etc/config/firewall.stock"
cp "$R/etc/config/firewall.stock" "$R/etc/config/firewall"; rm -f "$R/etc/xtrim/managed"
in_rt "uci add_list firewall.@zone[0].device=lan0; uci add_list firewall.@zone[1].device=wan0; uci commit firewall && fw4 start" || bad "fw4 start"
# Stub the signed member list and the service: router 10.77.0.1, no exit role, subnet 192.168.1.0/24.
mkdir -p "$R/usr/lib/xtrim" "$R/etc/xtrim"
cp "$GW" "$R/usr/lib/xtrim/gateway"; chmod 755 "$R/usr/lib/xtrim/gateway"
printf '#!/bin/sh\necho "10.77.0.1 self rt - 192.168.1.0/24 id"\n' >"$R/usr/lib/xtrim/xtrim"
printf '#!/bin/sh\nexit 0\n' >"$R/etc/init.d/xtrim"
chmod 755 "$R/usr/lib/xtrim/xtrim" "$R/etc/init.d/xtrim"
echo signed >"$R/etc/xtrim/network"
in_rt "/usr/lib/xtrim/gateway on" >/tmp/gwlab.on || bad "gateway on"
if grep -q 'Services on this router itself' /tmp/gwlab.on; then ok "gateway on tells hosts from the router"; else bad "gateway on message"; fi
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
matrix_default() {
    expect 0 cli 10.77.0.2 http://192.168.1.10/ "$1: member -> LAN host (FORWARD)"
    expect 7 cli 10.77.0.2 http://192.168.1.1/ "$1: member -> router LAN address (INPUT) refused"
    expect 7 cli 10.77.0.3 http://192.168.1.1/ "$1: other member -> router dashboard refused"
    expect 7 cli 10.77.0.2 http://192.168.1.1:8022/ "$1: member -> other router service refused"
    expect 7 wanc - http://203.0.113.1/ "$1: WAN client -> router dashboard refused"
}
echo "== default policy after xtrim gateway on"
in_rt "nft -s list ruleset" >/tmp/gwlab.before
matrix_default default
echo "== documented exception: dashboard for one member"
in_rt "uci batch <<'EOF'
set firewall.dashboard_alice=rule
set firewall.dashboard_alice.name='Dashboard for Alice'
set firewall.dashboard_alice.src='axispq'
set firewall.dashboard_alice.src_ip='10.77.0.2'
set firewall.dashboard_alice.dest_ip='192.168.1.1'
set firewall.dashboard_alice.proto='tcp'
set firewall.dashboard_alice.dest_port='80'
set firewall.dashboard_alice.target='ACCEPT'
EOF
uci commit firewall && fw4 reload" || bad "add exception"
expect 0 cli 10.77.0.2 http://192.168.1.10/ "exception: member -> LAN host still forwarded"
expect 0 cli 10.77.0.2 http://192.168.1.1/ "exception: authorized member -> dashboard"
expect 7 cli 10.77.0.3 http://192.168.1.1/ "exception: other member -> dashboard refused"
expect 7 cli 10.77.0.2 http://192.168.1.1:8022/ "exception: authorized member -> other router service refused"
expect 7 cli 10.77.0.2 http://10.77.0.1/ "exception: authorized member -> dashboard on member address refused"
expect 7 wanc - http://203.0.113.1/ "exception: WAN client -> dashboard refused"
echo "== service restart re-applies the roles (gateway sync) and keeps the exception"
in_rt "/usr/lib/xtrim/gateway sync" || bad "gateway sync"
expect 0 cli 10.77.0.2 http://192.168.1.1/ "after sync: authorized member -> dashboard"
expect 7 cli 10.77.0.3 http://192.168.1.1/ "after sync: other member -> dashboard refused"
echo "== remove the exception"
in_rt "uci delete firewall.dashboard_alice && uci commit firewall && fw4 reload" || bad "remove exception"
in_rt "nft -s list ruleset" >/tmp/gwlab.after
if cmp -s /tmp/gwlab.before /tmp/gwlab.after; then ok "ruleset identical to before the exception"; else bad "ruleset differs"; diff /tmp/gwlab.before /tmp/gwlab.after | head -20; fi
matrix_default removed
echo "== gateway off with an exception still present"
in_rt "uci batch <<'EOF'
set firewall.dashboard_alice=rule
set firewall.dashboard_alice.src='axispq'
set firewall.dashboard_alice.src_ip='10.77.0.2'
set firewall.dashboard_alice.proto='tcp'
set firewall.dashboard_alice.dest_port='80'
set firewall.dashboard_alice.target='ACCEPT'
EOF
uci commit firewall && fw4 reload"
if in_rt "/usr/lib/xtrim/gateway off" >/tmp/gwlab.off 2>&1; then echo "INFO gateway off succeeded"; else echo "INFO gateway off failed"; fi
sed 's/^/  | /' /tmp/gwlab.off | head -10
in_rt "uci -q get firewall.axispq_zone >/dev/null" && echo "INFO axispq zone still present" || echo "INFO axispq zone removed"
in_rt "uci -q get firewall.dashboard_alice >/dev/null" && echo "INFO exception section left in config"
in_rt "fw4 check" >/tmp/gwlab.check 2>&1; echo "INFO fw4 check rc=$?"; sed 's/^/  | /' /tmp/gwlab.check | head -5
[ $fail = 0 ] && echo "ALL PASS" || echo "SOME FAILED"
exit $fail
