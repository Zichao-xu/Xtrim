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
procd_open_instance() { :; }
procd_set_param() { echo "$*" >>"$d/params"; }
procd_close_instance() { :; }
gateway_mock() { test "$1" = sync && echo sync >>"$d/sync"; }
echo test >"$d/network"
start_service
test "$(cat "$d/sync")" = sync
# Exercise actual gateway configuration against an isolated fake firewall.
sed -e "s|/etc/axis-mesh-pq|$d|g;s|/usr/lib/axis-mesh/axis-mesh|$d/mesh|g;s|/etc/config/firewall|$d/firewall|g" gateway >"$d/gateway"
touch "$d/firewall"
cat >"$d/mesh" <<'EOF'
#!/bin/sh
case "$4" in --json) echo "$format" ;; *) echo '192.0.2.2 self' ;; esac
EOF
chmod +x "$d/mesh"
uci() {
    case "$1" in
        changes|commit) return 0 ;;
        batch) cat >>"$d/config" ;;
        -q) case "$3" in
            firewall.axispq_zone.name) echo "$zone" ;;
            firewall.axispq_in.dest_port) echo "$current" ;;
            firewall.axispq_dns_local) test -f "$d/rule" ;;
            *) return 1 ;;
        esac ;;
    esac
}
fw4() { :; }
jsonfilter() { cat; }
run_sync() ( set -- sync; . "$d/gateway" )
export format
zone=custom
current=42100
format=4
run_sync
test ! -e "$d/config"
format=7
run_sync
hub=$(sed -n 's/.*HUB_PORT = \([0-9]*\).*/\1/p' ../../mesh/native/wan.h)
grep -q "axispq_in.dest_port='$hub'" "$d/config"
! grep -q 'axispq_dns' "$d/config"
current=$hub
zone=axispq
run_sync
grep -q "axispq_dns_local.src_dip='192.0.2.2'" "$d/config"
touch "$d/rule"
: >"$d/config"
run_sync
test ! -s "$d/config"
port=$(sed -n 's/.*ExitDNSPort = \([0-9]*\).*/\1/p' ../../mesh/native/exit_dns.c)
test -n "$port"
grep -q "dest_port='$port'" gateway
grep -q -- "--interface=axis0 --except-interface=lo --bind-dynamic --port=$port .*--server=127.0.0.1" "$d/params"
grep -Fq "axispq_dns_local.src_dip='\$address'" gateway
grep -Fq "axispq_dns_local.src_dport='53'" gateway
grep -Fq "axispq_dns_local.dest_port='$port'" gateway
