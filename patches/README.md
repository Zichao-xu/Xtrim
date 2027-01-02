# Patches to AXIS

`axis.sh` applies `axis-loss-link.patch` to the pinned AXIS revision after fetching it.


## Automatic repair in this Mesh build

Xtrim on iOS, Android, macOS, Windows, Linux and OpenWrt runs the same
[Mesh transport](../mesh/native/repair.h). It feeds **already sealed** AXIS
data records into the E061 coder. The chosen driver continues to seal,
verify, filter and deliver the data. The AXIS handshake, authenticated
data format and replay window stay unchanged. The former Mesh home file
`link` is no longer needed. No app setting is required.

Only a proved direct UDP route with traffic can initiate repair. Two
separate missed probe rounds within the existing 15-second path lease
mark the route impaired. This is an empirical starting point. An isolated
late response does not qualify. A clean lease ages out the signal.
A new route resets the path estimate and requires fresh confirmation.
Queued records can finish across a change between verified routes to the
same pair. Losing the path, replacing the pair or changing the roster
clears the queue. Streams and unproved paths keep their existing behavior.

The two peers exchange a tagged request, reply and confirmation bound to
their current pair and random route tokens. A data frame can also carry
the confirmation. An older peer silently ignores the request. The sender
continues ordinary delivery until a matching reply. Requests stop when
the impairment or demand expires. A missed renewal stops new coding
after two member notice intervals and one proof timeout. Pending records
can finish on that same route for at most one additional lease. A renewed
confirmation can reuse those queues. A fresh route must negotiate again.
Diagnostic logs report negotiation, active counters
and the reason for releasing a queue.

The coder uses a 512-record working window (eight E061 blocks) and allocates
about 2.5 MB per active member on ARM64.
The repair queues share a 13 MiB budget. A full queue or an
unavailable allocation returns traffic to ordinary delivery. For short
blocks the expected parity share accumulates across blocks. The initial
empirical ceiling of one parity for two sources leaves room for selective
resends. It bounds parity counts, not total bytes. Small packet copies,
reports, retransmissions, and two-part datagrams can add overhead.

Run `sh mesh/tests/repair.sh` for negotiation, legacy peers, loss, selective
resends, recovery, memory bounds and route changes. `make test` also
checks path evidence and the existing UDP sizing and roaming cases.

## Original E061 measurements

The following tests used the earlier manual IP-layer experiment from
[AXIS issue 19](https://github.com/Zichao-xu/AXIS/issues/19), before Mesh
began making per-route decisions. They are historical results only.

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

On a clean path it costs about a quarter of the speed, and a BBR sender gains nothing at 2%. That experiment targeted a path
that loses packets. Loss that a real path makes by itself, such as weak Wi-Fi or cellular, has not been measured with
this version. An earlier kernel version gained 3 to 5 times there, unevenly, and small packets did not reliably improve.

To change it, edit `axis/`, then write the difference from the pinned revision back to the patch.
