#!/bin/sh
set -eu
src=$(dirname "$0")
out=$1
version=${2:-dev}
case "$version" in *[!a-zA-Z0-9._+-]*|'') exit 2;; esac
os=${3:-native}
arch=${4:-}
case "$arch" in arm64) cpu=aarch64;; amd64) cpu=x86_64;; '') cpu=;; *) exit 2;; esac
set -- -std=gnu11 -Os -Wall -Wextra "-DVERSION=\"$version\"" "$src/main.c" -o "$out"
case "$os" in
 native) exec "${CC:-cc}" "$@";;
 linux) exec zig cc -target "$cpu-linux-musl" -static -s "$@";;
 darwin) exec zig cc -target "$cpu-macos" -s "$@";;
 windows) exec zig cc -target "$cpu-windows-gnu" -s "$@" -lws2_32 -liphlpapi -ladvapi32 -lbcrypt;;
 *) exit 2;;
esac
