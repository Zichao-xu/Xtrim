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
