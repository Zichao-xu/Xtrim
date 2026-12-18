# Native Linux checks

Run as root inside a disposable Linux VM with TUN, iproute2, ping, util-linux,
nftables and Python 3.10+ for the test harness. Extract the matching Mesh archive
first. Keep its private axis-tun link next to the executable.

```sh
app="$PWD/axis-mesh/axis-mesh"
python3 native/interop.py "$app"
python3 lab/three.py "$app"
python3 lab/wan.py "$app"
for mode in dual v6 reverse remap reflexive roam diagnostics hairpin; do
    python3 lab/wan.py "$app" "--$mode" || exit 1
done
```

Other WAN scenarios and text logs are historical fixtures for open checklist
items. They do not establish native or real-network acceptance.
