#!/bin/sh
# The provider's own code on macOS: packet families, routes, reports and the status transport.
set -eu
cd "$(dirname "$0")/../../.."
out=$(mktemp -d)
trap 'rm -r "$out"' EXIT
clang -Wall -Wextra -Werror -fobjc-arc -framework Foundation mesh/ios/tests/status.m -o "$out/status"
clang -Os -Werror -fobjc-arc -Imesh/ios -framework Foundation -framework NetworkExtension mesh/ios/tests/report.m -o "$out/report"
"$out/status"
"$out/report"
