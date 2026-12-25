# The whole xtrim program for every target: client, Mesh and the AXIS engine pinned by axis.sh.
. ./deps.sh
set -- "$@" "-DVERSION=\"$version\"" "-DAXIS_VERSION=\"$(sed -n 's/^rev=.*# //p' ../../axis.sh)\"" ../../cli/main.c ../../cli/engine.c
