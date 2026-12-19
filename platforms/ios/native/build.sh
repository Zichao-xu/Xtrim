#!/bin/sh
set -eu
vendor=$(cd "$(dirname "$0")/../vendor" && pwd)
sh "$vendor/fetch-axis.sh"
export AXIS_VERSION=${AXIS_VERSION:-$(cut -c1-12 "$vendor/axis/.revision")}
exec sh "$vendor/axis/platform/ios/build.sh" "$@"
