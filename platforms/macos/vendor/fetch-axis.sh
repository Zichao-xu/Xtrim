#!/bin/bash
# AXIS 出口：axis-tun（Zichao-xu/AXIS 发布资产，macOS arm64 用户态）。
#
# 二进制不进 git：按固定版本 + sha256（取自该发布的 SHA256SUMS）拉取到 vendor/axis/<版本>/，
# 校验通过才放进 core/internal/tunnel/axisbin/，供 daemon 以 axis_embed 标签嵌入。
# 拉不到（离线、被墙）或校验不符只告警不失败：daemon 照常构建，只是 AXIS 出口不可选。
#
# 用法：fetch-axis.sh <core 目录>；成功时输出一行 "axis_embed"，供调用方加构建标签。
set -uo pipefail
VERSION="${AXIS_VERSION:-v5}"
ASSET=axis-tun-darwin-arm64
SUM="${AXIS_SHA256:-6ea8ade553c4a0bf0a67c641481dcee72f684757d8b9a18d545578b2612e908b}"
BASE="https://github.com/Zichao-xu/AXIS/releases/download/$VERSION"
CORE="${1:?core 目录}"
HERE="$(cd "$(dirname "$0")" && pwd)"
CACHE="$HERE/axis/$VERSION"
FILE="$CACHE/$ASSET"
OUT="$CORE/internal/tunnel/axisbin"

warn() { echo "warning: $*" >&2; }
sum() { shasum -a 256 "$1" | cut -d' ' -f1; }

mkdir -p "$CACHE"
if [ ! -f "$FILE" ] || [ "$(sum "$FILE")" != "$SUM" ]; then
	curl -fsSL -m 180 -o "$FILE.part" "$BASE/$ASSET" && mv "$FILE.part" "$FILE" || {
		rm -f "$FILE.part"
		warn "拉取 $ASSET ($VERSION) 失败，这次构建不带 AXIS 出口"
		rm -rf "$OUT"
		exit 0
	}
fi
if [ "$(sum "$FILE")" != "$SUM" ]; then
	warn "$ASSET 校验不符（期望 $SUM），已丢弃，这次构建不带 AXIS 出口"
	rm -f "$FILE"
	rm -rf "$OUT"
	exit 0
fi
mkdir -p "$OUT"
install -m 0755 "$FILE" "$OUT/$ASSET"
echo "$VERSION" > "$OUT/VERSION"
echo axis_embed
