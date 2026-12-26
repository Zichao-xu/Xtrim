# Patches to AXIS

`axis.sh` applies these to the pinned AXIS revision after fetching it.

## axis-loss-link.patch

Experimental loss repair (AXIS experiment E061, [issue 19](https://github.com/Zichao-xu/AXIS/issues/19)): coded
repairs, resending and pacing below TCP. **Off by default.** It works between two ends that both have it on. An end
with it on says so once a second while it has traffic for a peer, and sends as usual until that peer answers, so one
end may turn it on first and peers without it keep working. If a peer falls silent for 5 seconds it is sent to as
usual again.

One algorithm, `platform/kernel/klink.c`, serves every data path:

| Data path | Bound in | Turn on |
|---|---|---|
| Linux kernel | `platform/linux/kmod/link.c`, needs the driver built from this tree | `AXIS_LINK=1`, set by the engine in `/sys/module/axis/parameters/link` |
| Linux and macOS userspace | `core/tools/axis.c` through `core/tools/ulink.h` | `AXIS_LINK=1` in the environment of `xtrim` |
| iPhone and Android | `mesh/ios/flow.c` through `ulink.h` | `AXIS_LINK=1` in the process; the apps have no setting |
| macOS kernel | `platform/macos/kext/link.c`, needs the driver built from this tree; run on one Mac | `AXIS_LINK=1`; with an older driver the engine says so and uses userspace |
| Windows kernel | Not bound: needs a new signed driver; `AXIS_LINK` has no effect | |

On Linux and macOS an empty file `link` in the mesh home (`/var/lib/xtrim`, `/etc/xtrim` on a router) sets
`AXIS_LINK=1` for the engine at its next start, for services that pass no environment. Remove the file to turn it off.
Checked in a Linux guest, userspace, with the phone harness of `mesh/ios/tests/traffic.sh` set to `AXIS_LINK=1`: with
the file the engine has `AXIS_LINK=1` and pings pass both ways. That check predates the exchange above. With the
exchange, `traffic.sh` passes with it on at both ends, at either end alone and at neither.

It repairs IPv4 inside the tunnel. IPv6 inside goes as without it, on every data path.

It costs about 14 MB for each peer with traffic, which may exceed an iPhone extension's limit with several peers.
Lab, 100 Mbit/s and 120 ms round trip, TCP:

| | Off | On |
|---|---:|---:|
| 5% loss, Linux kernel | 0.9 to 1.0 | 70 to 76 Mbit/s (5 runs) |
| 5% loss, userspace | 2.3 to 2.9 | 66 to 76, median 74 (10 runs, below) |
| Clean, Linux kernel, 8 s | 83.0, 83.2 | 82.6, 84.1 |
| Clean, userspace, 8 s | 82.5, 79.1 | 78.3, 78.5 |
| Clean, userspace, 24 s | 86.0 | 86.1 |

The lab's netem drops what it is given whole, and userspace hands it UDP GSO batches of up to 64 frames, so its loss
came in bursts the kernel path never sees. Same guest, fresh engines each run, 12 s at 5% loss: userspace with UDP GSO
20 to 77 Mbit/s (29 runs, median 67), without it in a test build 66 to 76 (10 runs, median 74), the kernel path 69 to
76 (10 runs, median 72). On a clean path userspace with UDP GSO lost 3 to 5 small packets a run, without it none (4
runs each). Real paths lose single packets, so "On" at 5% in userspace is without UDP GSO; the other cells are with it.
With the exchange, Linux kernel, 100 Mbit/s, 80 ms round trip, 5% loss: 76 to 81 Mbit/s (3 runs each way), 75 to 83
without the exchange, 0.6 to 0.8 with one end or neither on. Clean: 90 to 92 on and off. An arm64 OpenWrt exit with it
on kept serving two members without it.

Real path, macOS kernel driver to an arm64 OpenWrt exit, both kernel paths, about 20 ms round trip, TCP in Mbit/s, 4 runs
each except where noted. The path itself lost nothing, so loss was added on the Mac, 2% each way:

| | Off | On |
|---|---:|---:|
| 2% loss, download, CUBIC sender | 3.6 to 4.3 | 74 to 85 |
| 2% loss, download, BBR sender | 84 to 100 | 66 to 85 |
| 2% loss, upload | 4.0 to 5.3 | 35 to 43 |
| Clean, download (2 runs off) | 110, 133 | 80 to 87 |
| Clean, upload (2 runs off) | 51, 53 | 34 to 49 |

On a clean path it costs about a quarter of the speed, and a BBR sender gains nothing at 2%. Turn it on only for a path
that loses packets. Loss that a real path makes by itself, such as weak Wi-Fi or cellular, has not been measured with
this version. An earlier kernel version gained 3 to 5 times there, unevenly, and small packets did not reliably improve.

To change it, edit `axis/`, then write the difference from the pinned revision back to the patch.
