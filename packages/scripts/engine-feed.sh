#!/usr/bin/env bash
# Sign a single self-contained metadata response. Never execute downloaded code.
set -euo pipefail
tag=$1
asset=axis-tun-darwin-arm64
[[ $tag =~ ^v[0-9]+(\.[0-9]+){0,2}$ ]]
wire=$(awk '$2=="AXIS_PROTOCOL_VERSION"{print $3}' engine/dataplane.h)
kif=$(awk '$2=="AXIS_KIF_VERSION"{print $3}' engine/axis_kif.h)
[[ $wire =~ ^[0-9]+$ && $kif =~ ^[0-9]+$ ]]
hash=$(awk -v name="$asset" '$2==name{print $1}' downloads/SHA256SUMS)
[[ $hash =~ ^[a-f0-9]{64}$ ]]
echo "$hash  engine/$asset" | sha256sum -c -
# Bump the host contract for incompatible profile, readiness or status changes.
printf 'AXIS-engine-1 %s %s %s %s %s\n' "$asset" "$tag" "$wire" "$kif" "$hash" > engine/message
openssl dgst -sha256 -sign "$AXIS_SIGNING_DIR/axis.rsa" -out engine/signature engine/message
openssl dgst -sha256 -verify site/keys/axis.pem -signature engine/signature engine/message
{ cat engine/message; openssl base64 -A -in engine/signature; echo; } > site/engine-darwin-arm64.txt
(cd site && sha256sum engine-darwin-arm64.txt >> SHA256SUMS)
