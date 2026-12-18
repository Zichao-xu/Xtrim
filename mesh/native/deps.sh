# Pinned, unmodified C sources. Share the download cache across targets.
fetch() {
    dir=build/$1-$2
    if [ ! -f "$dir/.verified" ]; then
        mkdir -p build
        archive=build/$1.tar.gz
        if [ ! -f "$archive" ]; then
            curl -fsSL --retry 3 "https://codeload.github.com/$4/$1/tar.gz/$2" -o "$archive.$$"
            mv "$archive.$$" "$archive"
        fi
        echo "$3  $archive" | shasum -a 256 -c -
        tar -xzf "$archive" -C build
        touch "$dir/.verified"
    fi
}
fetch libjuice 9924b454794e00237192c799b7d07d9c7b00af2e fae77ffe265e7d0634d70b19fe4d1b19de7268a2f89b48691a49768095f00338 paullouisageneau
set -- "$@" -I"$dir/src" -I"$dir/include" -I"$dir/include/juice" -DNO_SERVER -DJUICE_STATIC -DUSE_NETTLE=0 "$dir"/src/*.c
fetch miniupnp e1db7c47295d38b2b416c892779dae9afa434016 0ef406e3d0b4a922100719a4f3457a055a1476d906779901c9ff9f46cf1b827f miniupnp
u=$dir/miniupnpc
sed 's|OS/version|AXIS|;s/"version"/"2.3.5"/' "$u/miniupnpcstrings.h.in" > "$out/miniupnpcstrings.h"
set -- "$@" -I"$u/include" -I"$u/src" -I"$out" -DMINIUPNP_STATICLIB
for src in miniwget minixml igd_desc_parse minisoap miniupnpc upnpreplyparse upnpcommands upnpdev minissdpc connecthostport receivedata portlistingparse addr_is_reserved upnperrors; do
    set -- "$@" "$u/src/$src.c"
done

# One Mesh implementation for every target.
set -- "$@" main.c keys.c lan.c hubkey.c transport.c hub.c node.c stun.c mapping.c candidates.c ice_path.c exit_dns.c

fetch phc-winner-argon2 20190702 daf972a89577f8772602bf2eb38b6a3dd3d922bf5724d45e7f9589b5e830442c P-H-C
set -- "$@" -DARGON2_NO_THREADS -I"$dir/include" -I"$dir/src" "$dir/src/argon2.c" \
    "$dir/src/core.c" "$dir/src/encoding.c" "$dir/src/ref.c" "$dir/src/blake2/blake2b.c"
