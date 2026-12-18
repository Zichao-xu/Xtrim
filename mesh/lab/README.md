# Native Linux checks

Run as root inside a disposable Linux VM with TUN, iproute2, ping, util-linux,
nftables and Python 3.10+ for the test harness. Extract the matching Mesh archive
first. Keep its private axis-tun link next to the executable.

```sh
app="$PWD/axis-mesh/axis-mesh"
python3 native/interop.py "$app"
python3 lab/three.py "$app"
python3 lab/three.py "$app" --live
python3 lab/wan.py "$app"
for mode in dual v6 reverse remap reflexive roam diagnostics hairpin; do
    python3 lab/wan.py "$app" "--$mode" || exit 1
done
```

Run the live roster case once without the AXIS module and again with the
matching driver loaded in the disposable VM. It checks the TCP stream and
both handshake timestamps during signed host-route changes. The last
two lines show the actual data path.

For the additional WAN cases, use iproute2 with tc/netem, coturn, OpenSSL
for the fixture certificate, conntrack-tools and miniupnpd with nftables,
IGD v2 and the IGD v1 mode switch. Set UPNP_ROOT to the installation
prefix containing etc/miniupnpd/nft_init.sh and usr/sbin/{miniupnpd,conntrack}.
Set TURNSERVER to the absolute path of the coturn executable.
These tests run as root and create temporary network namespaces. Use a
disposable guest with no route from the test networks to external hosts.

```sh
for mode in multi igd1 upnp pmp pcp auto recovery nested idle tcp ice turn member; do
    python3 lab/wan.py "$app" "--$mode" || exit 1
done
```

The lab uses a real gateway daemon and checks traffic from a second
network. A lease alone never establishes connectivity. The TURN case
checks server logs for two zero-lifetime refreshes. The idle case reports
an hourly estimate based on the observed test window. These tests do
not establish real-network or physical router compatibility.
