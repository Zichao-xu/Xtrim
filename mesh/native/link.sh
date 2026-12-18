#!/bin/bash
# Use the caller's known hosts and SSH identity. Only local Mesh needs sudo.
set -euo pipefail
[[ $# == 1 && $1 =~ ^[a-zA-Z0-9_][a-zA-Z0-9_.@-]*$ ]] || {
    echo 'Usage: axis link SSH_DESTINATION' >&2
    exit 2
}
mesh="$(dirname "$0")/axis-mesh"
home=/var/lib/axis-mesh-pq
bundle="$home/linked"
remote=(/usr/bin/ssh -T -o StrictHostKeyChecking=yes -o ForwardAgent=no -o ClearAllForwardings=yes "$1")
umask 077
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
echo 'Linking a trusted OpenWrt gateway. This enables boot, UDP 42100 and LAN/WAN forwarding.'
"${remote[@]}" 'axis gateway card' > "$tmp/router"
sudo "$mesh" init 10.203.77.2 > "$tmp/client"
if ! sudo test -d "$bundle"; then
    if sudo test -e "$home/network"; then
        echo 'Existing membership found. Use a fresh home for a new link.' >&2
        exit 1
    fi
    sudo "$mesh" sign "$bundle" "$tmp/client" "$tmp/router"
fi
sudo "$mesh" enroll "$bundle"
sudo cat "$bundle/admin.pub" "$bundle/members.pq" | "${remote[@]}" 'axis gateway enable' > "$tmp/routes"
sudo tee "$home/gateway.new" < "$tmp/routes" >/dev/null
sudo mv "$home/gateway.new" "$home/gateway"
echo 'Linked. Run axis connect or axis connect --exit-v4. IPv6 stays local.'
