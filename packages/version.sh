#!/bin/sh
# The one version of a release. The Mac app is built from it, tests/docs/check-readme.py compares the phone app.
sed -n 's/.*MARKETING_VERSION: "\(.*\)"/\1/p' "$(dirname "$0")/../platforms/macos/project.yml" | sort -u
