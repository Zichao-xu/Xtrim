#!/bin/bash
# AXIS 出口：axis-tun（Zichao-xu/AXIS 发布资产，macOS arm64 用户态）。
#
# 二进制不进 git：按固定版本 + sha256（取自该发布的 SHA256SUMS）拉取到 vendor/axis/<版本>/，
# 校验通过才放进 core/internal/tunnel/axisbin/，供 daemon 以 axis_embed 标签嵌入。
# 拉不到（离线、被墙）或校验不符时停止构建，避免发布缺少引擎的版本。
#
# 用法：fetch-axis.sh <core 目录>；成功时输出一行 "axis_embed"，供调用方加构建标签。
set -euo pipefail
VERSION="${AXIS_VERSION:-v11}"
ASSET=axis-tun-darwin-arm64
SUM="${AXIS_SHA256:-6264161fd86c0cadab1f085e57911d14503ca205febfca39429a40e2df3cf704}"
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
		warn "拉取 $ASSET ($VERSION) 失败，停止构建"
		rm -rf "$OUT"
		exit 1
	}
fi
if [ "$(sum "$FILE")" != "$SUM" ]; then
	warn "$ASSET 校验不符（期望 $SUM），已丢弃，停止构建"
	rm -f "$FILE"
	rm -rf "$OUT"
	exit 1
fi
mkdir -p "$OUT"
install -m 0755 "$FILE" "$OUT/$ASSET"
echo "$VERSION" > "$OUT/VERSION"
# Mesh owns its signed roster and routes. Pin the complete release before extracting either tool.
MESH_VERSION=v11
ZIP="$HERE/axis/$MESH_VERSION/axis-darwin-arm64.zip"
mkdir -p "$(dirname "$ZIP")"
MESH_SUM=3c54f395bae89de1060c5ba24ceb55ff718d036ad6f4f23c5b7a053a14ff7c08
if [ ! -f "$ZIP" ] || [ "$(sum "$ZIP")" != "$MESH_SUM" ]; then
    curl -fsSL --retry 3 -m 180 -o "$ZIP.part" "https://github.com/Zichao-xu/AXIS/releases/download/$MESH_VERSION/axis-darwin-arm64.zip"
    mv "$ZIP.part" "$ZIP"
fi
[ "$(sum "$ZIP")" = "$MESH_SUM" ] || exit 1
unzip -p "$ZIP" axis-darwin-arm64/axis >"$OUT/axis"
unzip -p "$ZIP" axis-darwin-arm64/lib/axis-mesh/axis-mesh >"$OUT/axis-mesh"
echo "$MESH_VERSION" >"$OUT/MESH_VERSION"
echo axis_embed
