.PHONY: all axis test
# The program for this system in build/: the client, the AXIS engine beside it and Mesh below.
all: axis
	mkdir -p build/lib
	sh cli/build.sh build/axis
ifeq ($(shell uname -s),Darwin)
	$(MAKE) -C axis/core build/axis-tun
	cp axis/core/build/axis-tun build/axis-tun
	sh mesh/native/darwin.sh
else
	./mesh/package.sh
	case "$$(uname -m)" in aarch64|arm64) cpu=arm64 ;; x86_64) cpu=amd64 ;; *) exit 2 ;; esac; \
	tar -xzf mesh/native/build/pq/packages/axis-mesh-linux-$$cpu.tar.gz -C build/lib
	cp build/lib/axis-mesh/axis-tun build/axis-tun
endif
axis:
	sh axis.sh
test: axis
	sh mesh/tests/exit-routes.sh
	sh cli/test.sh
	cd mesh && python3 -m unittest discover -s tests
