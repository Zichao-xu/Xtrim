# AXIS engine update library

This C library is for hosts embedding the macOS arm64 tunnel engine.
It is independent of the terminal and never installs drivers or edits
membership. Existing signed feed entries and engine cache files are
accepted. Hosts using the former Go API need to switch to [update.h](update.h).

Build in this directory. Generate the key header from the repository's
pinned key at build time. Never fetch a replacement key from the feed.

```sh
build=$(mktemp -d)
xxd -i -n pinned axis.pem > "$build/pinned.h"
cc -std=c11 -Os -I"$build" -c update.c -o "$build/update.o"
sh test.sh
```

Link the object with `-framework Security -framework CoreFoundation -lcurl -lresolv`.
Use a private service-owned directory. Open one manager per directory
with the version of the embedded engine. Call `axis_updates_check` on a
worker thread at startup and on a timer. Concurrent checks coalesce.
Read `axis_updates_status` by value.

At a connection boundary, call `axis_updates_start` with the embedded
bytes and a readiness callback. The bytes are borrowed during the callback.
Return zero only after verifying readiness. Stop a failed child before
returning a failure so that the previous verified engine can start.
Close only after all calls have completed.
