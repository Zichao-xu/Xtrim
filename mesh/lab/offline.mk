# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# From the repository root run make -C core -f ../mesh/lab/offline.mk offline
include Makefile
.PHONY: offline
offline: $(AUTH) $(NATIVE)
	@set -eu; d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	$(CC) $(CFLAGS) $(INC) $(PQ) -I../mesh/connect -I../mesh/native ../mesh/lab/offline.c \
	    ../mesh/native/keys.c ../mesh/connect/net.c $^ -o "$$d/check"; cd "$$d"; ./check

.PHONY: peer-scale offline-model
peer-scale: $(NATIVE)
	@set -eu; d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	for flags in -DTEST_REMOTES=16 -DTEST_REMOTES=17 ''; do \
	    $(CC) $(CFLAGS) -Itests/host $(INC) $$flags ../mesh/lab/peer-scale.c $^ -o "$$d/check"; \
	    "$$d/check"; \
	done

PROVERIF ?= proverif
offline-model:
	@set -eu; d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	src=../mesh/lab/offline.pv; \
	sed 's/(in(net,(bearerproof/(!in(net,(bearerproof/' "$$src" >"$$d/repeat.pv"; \
	"$(PROVERIF)" "$$src" >"$$d/normal"; \
	"$(PROVERIF)" "$$d/repeat.pv" >"$$d/repeat"; \
	grep '^RESULT .*approved.* is true' "$$d/normal"; \
	grep '^RESULT .*a = b is true' "$$d/normal"; \
	grep '^RESULT not event(admitted.* is false' "$$d/normal"; \
	grep '^RESULT .*a = b is false' "$$d/repeat"
