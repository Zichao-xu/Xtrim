.PHONY: all axis test
# The programs for this system in build/xtrim.
all: axis
	mkdir -p build
ifeq ($(shell uname -s),Darwin)
	sh mesh/native/darwin.sh
else
	./mesh/package.sh
	case "$$(uname -m)" in aarch64|arm64) cpu=arm64 ;; x86_64) cpu=amd64 ;; *) exit 2 ;; esac; \
	tar -xzf mesh/native/build/pq/packages/xtrim-linux-$$cpu.tar.gz -C build --strip-components=1
endif
axis:
	sh axis.sh
test: axis
	version=$$(sh packages/version.sh) && test -s "docs/releases/v$$version.md" && test -s "docs/releases/v$$version.zh-CN.md" && grep -Fq "version: \"$$version.0.0+$$version\"" app/pubspec.lock
	sh mesh/tests/exit-routes.sh
	sh mesh/tests/stun-observers.sh
	sh mesh/tests/connect.sh
	sh cli/test.sh
	python3 mesh/tests/reasons.py
	python3 -B packages/scripts/test_downloads.py
	python3 -B packages/scripts/test_publish.py
	cd mesh && python3 -m unittest discover -s tests
