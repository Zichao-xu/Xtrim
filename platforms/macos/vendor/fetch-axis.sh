#!/bin/bash
# AXIS 出口：axis-tun（Zichao-xu/AXIS 发布资产，macOS arm64 用户态）。
#
# 二进制不进 git：按固定版本 + sha256（取自该发布的 SHA256SUMS）拉取到 vendor/axis/<版本>/，
# 校验通过才放进 core/internal/tunnel/axisbin/，供 daemon 以 axis_embed 标签嵌入。
# 拉不到（离线、被墙）或校验不符时停止构建，避免发布缺少引擎的版本。
#
# 用法：fetch-axis.sh <core 目录>；成功时输出一行 "axis_embed"，供调用方加构建标签。
set -euo pipefail
VERSION="${AXIS_VERSION:-v8}"
ASSET=axis-tun-darwin-arm64
SUM="${AXIS_SHA256:-3c030e24bcea4d581b2732e53cc30f3b6d94e7722a4d7a7df2663aace05b5913}"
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
echo axis_embed
