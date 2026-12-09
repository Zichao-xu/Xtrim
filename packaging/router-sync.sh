#!/bin/sh
# Xtrim 路由器端脚本：经 ssh 以 `sh -s -- <命令> [参数]` 在路由器上执行（脚本从 stdin 传入）。
# App 与命令行工具 xtrim 共用这一份，改这里两边同时生效。只用 busybox 也有的命令。
#
#   probe                      找出路由器上的 mihomo（OpenClash / Nikki / 原生 mihomo），
#                              逐行输出 key=value：dir config plugin controller secret
#   fetch <dir> <config> <geo> 把配置与数据打包成 tar.gz 写到 stdout；配置一律以 config.yaml 存入包里。
#                              geo=1 时带上 GEO 数据库（体积大，首次同步才要）
#   authorize <公钥>            把本机公钥加进路由器的 authorized_keys（dropbear 与 OpenSSH 位置不同）
#
# 退出码：3 找不到 mihomo 的配置目录；4 配置文件不存在。

set -u
cmd="${1:-probe}"

yaml_top() { # 取 yaml 顶层标量：yaml_top 文件 键
	sed -n "s/^$2:[[:space:]]*//p" "$1" 2>/dev/null | head -n 1 | sed "s/[[:space:]]*#.*$//; s/^[\"']//; s/[\"']$//"
}

# 从正在运行的内核进程参数里取 -d 目录、-f 配置（最准：就是内核实际在用的那份）
from_process() {
	ps w 2>/dev/null | grep -E '(mihomo|clash)( |$)' | grep -v grep | while read -r line; do
		d=$(echo "$line" | sed -n 's/.* -d \([^ ]*\).*/\1/p')
		f=$(echo "$line" | sed -n 's/.* -f \([^ ]*\).*/\1/p')
		[ -n "$d" ] || continue
		[ -n "$f" ] || f="$d/config.yaml"
		[ -f "$f" ] && { echo "$d|$f"; break; }
	done
}

locate() {
	found=$(from_process)
	if [ -z "$found" ]; then
		for cand in /etc/mihomo/config.yaml /etc/nikki/run/config.yaml /etc/openclash/config.yaml; do
			[ -f "$cand" ] && { found="$(dirname "$cand")|$cand"; break; }
		done
	fi
	[ -n "$found" ] || exit 3
	DIR=${found%%|*}
	CONFIG=${found#*|}
}

plugin_of() {
	case "$1" in
	/etc/openclash*) echo openclash ;;
	/etc/nikki*) echo nikki ;;
	*) echo mihomo ;;
	esac
}

case "$cmd" in
probe)
	locate
	plugin=$(plugin_of "$DIR")
	controller=$(yaml_top "$CONFIG" external-controller)
	secret=$(yaml_top "$CONFIG" secret)
	# OpenClash 生成的配置里通常有这两项；没有时退回 uci 里的设置
	if [ "$plugin" = openclash ] && command -v uci >/dev/null 2>&1; then
		[ -n "$controller" ] || { p=$(uci -q get openclash.config.cn_port); [ -n "$p" ] && controller="0.0.0.0:$p"; }
		[ -n "$secret" ] || secret=$(uci -q get openclash.config.dashboard_password)
	fi
	echo "dir=$DIR"
	echo "config=$CONFIG"
	echo "plugin=$plugin"
	echo "controller=$controller"
	echo "secret=$secret"
	;;
fetch)
	DIR="${2:-}"
	CONFIG="${3:-}"
	GEO="${4:-0}"
	if [ -z "$DIR" ]; then locate; fi
	[ -n "$CONFIG" ] || CONFIG="$DIR/config.yaml"
	cd "$DIR" 2>/dev/null || exit 3
	[ -f "$CONFIG" ] || exit 4
	# 用符号链接拼一个临时目录，tar -h 跟随链接：配置换名为 config.yaml，其余按原名
	stage=$(mktemp -d /tmp/xtrim-sync.XXXXXX) || exit 5
	trap 'rm -rf "$stage"' EXIT
	ln -s "$CONFIG" "$stage/config.yaml"
	set -- config.yaml
	items="airport.yaml rule_provider ruleset rules proxy_provider"
	[ "$GEO" = 1 ] && items="$items GeoIP.dat GeoSite.dat Country.mmdb ASN.mmdb"
	for f in $items; do
		if [ -e "$DIR/$f" ]; then
			ln -s "$DIR/$f" "$stage/$f"
			set -- "$@" "$f"
		fi
	done
	tar czhf - -C "$stage" "$@"
	;;
authorize)
	key="${2:-}"
	[ -n "$key" ] || { echo "缺少公钥" >&2; exit 2; }
	if ps w 2>/dev/null | grep -v grep | grep -q dropbear && [ -d /etc/dropbear ]; then
		file=/etc/dropbear/authorized_keys
	else
		file="$HOME/.ssh/authorized_keys"
	fi
	mkdir -p "$(dirname "$file")" && chmod 700 "$(dirname "$file")"
	touch "$file" && chmod 600 "$file"
	grep -qxF "$key" "$file" || echo "$key" >>"$file"
	echo "file=$file"
	;;
*)
	echo "未知命令: $cmd" >&2
	exit 2
	;;
esac
