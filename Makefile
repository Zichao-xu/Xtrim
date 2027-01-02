# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
.PHONY: all axis test
# The programs for this system in build/xtrim.
all: axis
	mkdir -p build
ifeq ($(shell uname -s),Darwin)
	sh cli/build.sh darwin "$$(uname -m)"
else
	sh packages/linux.sh
	case "$$(uname -m)" in aarch64|arm64) cpu=arm64 ;; x86_64) cpu=amd64 ;; *) exit 2 ;; esac; \
	tar -xzf build/packages/xtrim-linux-$$cpu.tar.gz -C build --strip-components=1
endif
axis:
	sh axis.sh
test: axis
	version=$$(sh packages/version.sh) && test -s "docs/releases/v$$version.md" && test -s "docs/releases/v$$version.zh-CN.md"
	python3 -B platforms/check.py
	sh mesh/tests/exit-routes.sh
	sh mesh/tests/stun-observers.sh
	sh mesh/tests/connect.sh
	sh mesh/tests/path-cache.sh
	sh mesh/tests/repair.sh
	sh cli/test.sh
	python3 mesh/tests/reasons.py
	python3 -B packages/scripts/test_downloads.py
	python3 -B packages/scripts/test_publish.py
	cd mesh && python3 -m unittest discover -s tests
