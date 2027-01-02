#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Exercise the OpenWrt lifecycle without starting a daemon or touching UCI.
set -eu
cd "$(dirname "$0")/../openwrt"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
sed -e "s|/etc/xtrim|$d|g;s|/etc/init.d/xtrim|$d/service|g" ../postinst >"$d/post"
cat >"$d/service" <<'MOCK'
#!/bin/sh
case "$1" in
    running) test -f "$(dirname "$0")/running" ;;
    start) touch "$(dirname "$0")/refreshed" ;;
    *) exit 1 ;;
esac
MOCK
chmod +x "$d/service"
touch "$d/running"
IPKG_INSTROOT=/staging sh "$d/post"
test ! -f "$d/refreshed"
rm "$d/running"
sh "$d/post"
test ! -f "$d/refreshed"
touch "$d/running"
sh "$d/post"
test -f "$d/refreshed"

sed -e "s|/etc/xtrim|$d|g;s|/usr/sbin/dnsmasq|$d/service|g;s|/usr/lib/xtrim/gateway|gateway_mock|g" xtrim.init >"$d/init"
. "$d/init"
procd_open_instance() { :; }
procd_set_param() { echo "$*" >>"$d/params"; }
procd_close_instance() { :; }
gateway_mock() { test "$1" = sync && echo sync >>"$d/sync"; }
echo test >"$d/network"; touch "$d/managed"
start_service
test "$(cat "$d/sync")" = sync
grep -qx "file /usr/lib/xtrim/xtrim" "$d/params" # without it procd keeps the old program after an upgrade
# Exercise actual gateway configuration against an isolated fake firewall.
sed -e "s|/etc/xtrim|$d|g;s|/usr/lib/xtrim/xtrim|$d/mesh|g;s|/etc/config/firewall|$d/firewall|g;s|/etc/init.d/xtrim|$d/service|g" gateway >"$d/gateway"
touch "$d/firewall"
printf '#!/bin/sh\necho "192.0.2.2 self member-1 $role $subnet 00"\n' >"$d/mesh"
chmod +x "$d/mesh"
uci() {
    case "$1" in
        changes|commit) return 0 ;;
        batch) cat >>"$d/config" ;;
        -q) return 1 ;;
    esac
}
fw4() { :; }
run() ( set -- "$1"; . "$d/gateway" )
export role subnet
role=peer subnet=-
rm -f "$d/managed"
run sync
test ! -e "$d/config"
printf '#!/bin/sh\nexit 0\n' >"$d/service"
run on >/dev/null
hub=$(sed -n 's/.*HUB_PORT = \([0-9]*\).*/\1/p' ../../mesh/native/mesh.h)
grep -q "axispq_in.dest_port='$hub'" "$d/config"
! grep -q 'axispq_dns\|axispq_wan\|axispq_lan' "$d/config"
: >"$d/config"
role=exit subnet=192.168.1.0/24
run sync
grep -q "axispq_dns_local.src_dip='192.0.2.2'" "$d/config"
grep -q "axispq_wan.dest='wan'" "$d/config"
grep -q "axispq_lan.dest='lan'" "$d/config"
port=$(sed -n 's/.*ExitDNSPort = \([0-9]*\).*/\1/p' ../../mesh/native/exit_dns.c)
test -n "$port"
grep -q "dest_port='$port'" gateway
grep -q -- "--interface=axis0 --except-interface=lo --bind-dynamic --port=$port .*--server=127.0.0.1" "$d/params"
grep -Fq "axispq_dns_local.src_dport='53'" gateway
grep -Fq "axispq_dns_local.dest_port='$port'" gateway
run off
test ! -f "$d/managed"
echo "OpenWrt lifecycle and gateway roles passed"

# Exercise fw3 without running the host's firewall commands.
unset -f fw4
sed -e 's/command -v fw4/false/g;s/iptables-save/save_rules/g;s/iptables-restore/restore_rules/g' \
    -e "s|/proc/sys/net/ipv4/ip_forward|$d/forward|g" "$d/gateway" >"$d/legacy"
echo 1 >"$d/forward"
fw3() { echo br-lan; }
ip() {
    case "$*" in
        *default) echo "default via 192.168.5.1 dev $dev" ;;
        *) echo '192.168.5.0/24 proto kernel' ;;
    esac
}
uci() {
    case "$*" in
        '-q get dhcp.'*) echo 0 ;;
        '-q get '*) return 1 ;;
        "changes firewall") test ! -e "$d/pending" || echo staged ;;
        *) echo "$*" >>"$d/uci" ;;
    esac
}
save_rules() {
    if [ "$2" = nat ]; then
        echo "-A POSTROUTING -o $dev -j zone_lan_postrouting"
        echo '-A zone_lan_postrouting -m comment --comment "!fw3" -j MASQUERADE'
        echo '-A PREROUTING -p udp --dport 53 -j REDIRECT --to-ports 53'
    fi
    if [ "$2" = filter ]; then
        echo '-A INPUT -i axis0 -m comment --comment Xtrim-fw3 -j DROP'
    fi
}
restore_rules() {
    case "$*" in
        '--test --noflush') cat >/dev/null; test ! -e "$d/fail" ;;
        --noflush) cat >>"$d/applied" ;;
        *) return 1 ;;
    esac
}
legacy_run() ( set -- "$1"; . "$d/legacy" )
role=exit subnet=- dev=br-lan
legacy_run on >/dev/null
grep -q "gateway sync" "$d/fw3"
grep -q 'axispq_hook.reload=1' "$d/uci"
grep -q -- '-D INPUT -i axis0 .*Xtrim-fw3 -j DROP' "$d/applied"
grep -q -- '-I FORWARD -i axis0 -o br-lan .* -j ACCEPT' "$d/applied"
grep -q -- '-I FORWARD -i axis0 -d 192.168.5.0/24 .* -j DROP' "$d/applied"
test "$(grep -c -- "-j REDIRECT --to-ports $port" "$d/applied")" = 2
! grep -q -- '-D PREROUTING' "$d/applied"
test "$(grep -c TCPMSS "$d/applied")" = 2
start_exit_dns
grep -q -- '--resolv-file=/etc/resolv.conf' "$d/params"
: >"$d/applied"
dev=wan0
legacy_run sync
grep -q -- '-o wan0 .* -j ACCEPT' "$d/applied"
: >"$d/applied"
role=peer subnet=192.168.5.0/24
legacy_run sync
grep -q -- '-o br-lan -d 192.168.5.0/24 .* -j ACCEPT' "$d/applied"
! grep -q -- '-o wan0\|42153' "$d/applied"
: >"$d/applied"
subnet=-
legacy_run sync
! grep -q -- '-I FORWARD .*ACCEPT\|42153' "$d/applied"
: >"$d/applied"
touch "$d/pending"
if legacy_run on 2>/dev/null; then exit 1; fi
rm "$d/pending"
touch "$d/fail"
if legacy_run sync 2>/dev/null; then exit 1; fi
rm "$d/fail"
test ! -s "$d/applied"
legacy_run off
test ! -e "$d/fw3"
test ! -e "$d/managed"
! grep -q -- '^-I ' "$d/applied"
echo "fw3 WAN, shared LAN, signed roles, DNS and failure handling passed"
# A legacy procd can leave the old process alive after acknowledging stop.
# The restart must wait for both old PIDs, without affecting the real host.
(
    . "$d/init"
    ubus() { echo '{}'; }
    jsonfilter() { cat >/dev/null; echo 101; echo 102; }
    stop() { echo stop >>"$d/events"; }
    kill() {
        test "$1" = -0
        test ! -f "$d/seen-$2" || return 1
        touch "$d/seen-$2"
        echo "$2" >>"$d/events"
    }
    sleep() { :; }
    start() { echo start >>"$d/events"; }
    restart
    test "$(cat "$d/events")" = "$(printf 'stop\n101\n102\nstart')"
)
echo "fw3 stop and start ordering passed"
