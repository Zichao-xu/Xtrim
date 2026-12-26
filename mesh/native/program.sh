# The whole xtrim program for every target: client, Mesh and the AXIS engine pinned by axis.sh.
. ./deps.sh
set -- "$@" "-DVERSION=\"$version\"" "-DAXIS_VERSION=\"$(git -C ../../axis rev-parse --short=12 HEAD)\"" ../../cli/main.c ../../cli/engine.c
