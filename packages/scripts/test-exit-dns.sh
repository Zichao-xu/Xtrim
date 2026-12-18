#!/bin/sh
# Exercise the OpenWrt lifecycle without starting a daemon or touching UCI.
set -eu
cd "$(dirname "$0")/../openwrt"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
sed -e "s|/etc/axis-mesh-pq|$d|g;s|/etc/init.d/axis-mesh|$d/service|g" postinst >"$d/post"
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
sh "$d/post"
test ! -f "$d/refreshed"
touch "$d/managed"
IPKG_INSTROOT=/staging sh "$d/post"
test ! -f "$d/refreshed"
rm "$d/running"
sh "$d/post"
test ! -f "$d/refreshed"
touch "$d/running"
sh "$d/post"
test -f "$d/refreshed"

sed -e "s|/etc/axis-mesh-pq|$d|g;s|/usr/sbin/dnsmasq|$d/service|g;s|/usr/lib/axis-mesh/gateway|gateway_mock|g" axis.init >"$d/init"
. "$d/init"
procd_open_instance() { test "$1" = exit_dns; }
procd_set_param() { echo "$*" >>"$d/params"; }
procd_close_instance() { :; }
uci() {
    case "$3" in
        firewall.axispq_zone.name) echo "$zone" ;;
        firewall.axispq_dns_local) test -f "$d/rule" ;;
        *) exit 1 ;;
    esac
}
gateway_mock() { test "$1" = upgrade-dns && echo added >>"$d/rule"; }
zone=custom
start_exit_dns
test ! -e "$d/rule"
zone=axispq
start_exit_dns
start_exit_dns
test "$(cat "$d/rule")" = added
port=$(sed -n 's/.*ExitDNSPort = \([0-9]*\).*/\1/p' ../../mesh/native/exit_dns.c)
test -n "$port"
grep -q "dest_port='$port'" gateway
grep -q -- "--interface=axis0 --except-interface=lo --bind-dynamic --port=$port .*--server=127.0.0.1" "$d/params"
grep -Fq "axispq_dns_local.src_dip='\$address'" gateway
grep -Fq "axispq_dns_local.src_dport='53'" gateway
grep -Fq "axispq_dns_local.dest_port='$port'" gateway
