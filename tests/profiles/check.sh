#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
swiftc platforms/macos/WgSense/{ProfileKind,ProfileFileStore}.swift tests/profiles/main.swift -o "$temp/check"
"$temp/check"
(cd core && go list -deps ./...) >"$temp/deps"
if grep -Ei 'wireguard|wintun' "$temp/deps"; then exit 1; fi
kernel=core/internal/mihomo/bin/mihomo-darwin-arm64
if [[ -x "$kernel" ]]; then
    go version -m "$kernel" >"$temp/modules"
    if grep -Ei 'wireguard|wintun' "$temp/modules"; then exit 1; fi
    openssl ecparam -name prime256v1 -genkey -noout -out "$temp/fixture.pem"
    priv=$(openssl ec -in "$temp/fixture.pem" -outform DER 2>/dev/null | openssl base64 -A)
    pub=$(openssl ec -in "$temp/fixture.pem" -pubout -outform DER 2>/dev/null | openssl base64 -A)
    for kind in masque wireguard; do
        cat >"$temp/test.yaml" <<YAML
proxies:
  - {name: test, type: $kind, server: 192.0.2.1, port: 443, ip: 192.0.2.2, private-key: "$priv", public-key: "$pub"}
rules:
  - MATCH,test
YAML
        if "$kernel" -t -d "$temp" -f "$temp/test.yaml" >"$temp/log" 2>&1; then
            test "$kind" = masque
        else
            test "$kind" = wireguard && grep -iq 'unsupport.*proxy type.*wireguard' "$temp/log" || { cat "$temp/log"; exit 1; }
        fi
    done
fi
