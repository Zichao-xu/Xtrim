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
missed probe rounds within the existing 15-second path lease indicate
impairment. A clean lease ages out that signal. A long route (three round
trips would take at least one probe interval) can negotiate in advance.
That avoids losing several TCP flights before the first repair. Active
checks use the existing half interval without extending proof deadlines.
A new route resets the path estimate and requires fresh confirmation.
Queued records can finish across a change between verified routes to the
same pair. Losing the path, replacing the pair or changing the roster
clears the queue. Streams and unproved paths keep their existing behavior.

The two peers exchange an XL2 request, reply and confirmation bound to
their current pair and random route tokens. A data frame can also carry
the confirmation. XL1 peers ignore XL2 and keep ordinary delivery. Each
data frame carries a four-byte selector. Both tokens and the full challenge
are reconstructed for authentication, with the full tag still on the wire.
The Mesh MTU reserves room for the largest repair header inside a 1500-byte
IPv6 packet. Larger legacy records can still be received.
Ordinary delivery continues until a matching reply. While waiting for
initial confirmation, retry on the ordinary probe interval using the
same challenge and its original deadline. Requests stop when
demand expires. A missed renewal stops new coding after three member
notice intervals and one proof timeout. Pending records
can finish on that same route for at most one additional lease. A renewed
confirmation can reuse those queues. A fresh route must negotiate again.
Diagnostic logs report negotiation, active counters
and the reason for releasing a queue.

The original queue could hold only 384 outstanding records, less than a
third of one flight at 100 Mbps and 150 ms. XL2 uses the 4096-record replay
window with two blocks reserved. A full queue pauses reads from that
member's local bridge until feedback or expiry. The local bridge and
outer data sockets request receive space for a flight so bursts do not
crowd out route proofs. OS limits may apply. Each active coder needs about
12.8 MiB on ARM64. The shared budget is 16 MiB for mobile packet flows and
32 MiB elsewhere. Peers beyond the budget continue ordinary delivery.

XL2 assigns 192 source and 64 parity positions per block. Standalone E061
retains its 64-source format. Mesh relies on the inner transport for pacing.
The following are empirical defaults from the 150 ms lab, not guarantees.
Start with a 10% loss estimate. Apply it as a floor for small packets if
no report has arrived for three round trips. Allow 5 ms for the first
quarter window after such a gap in large records, for blocks under 20
records, then up to 25 ms for bulk. Start with one
repair per three sources, then size parity from measured loss. A receipt
bitmap showing at least five consecutive missing sources followed by a
received source raises the floor to one per five for one window. Send
the first copies of all requested records before the second pass, so a
single burst is less likely to erase both copies. The available parity positions and the
original one-per-two budget cap both floors. Unspent credit up to one
block can cover short tails. After startup, two clean
blocks and no path loss signal let the sender bypass coding until fresh
loss or idle. Reports, retransmissions,
small-packet copies and split datagrams contribute additional traffic.
After an idle gap the new round replaces stale loss history. When a
short startup flight (at most two initial TCP windows of ten records)
goes silent on a lossy path, allow one single-copy sweep after the
ordinary timeout. Seed the timer with the proved path RTT on negotiation
and handover. Reports separate timeout retransmissions from resends
triggered by gaps. A second copy is reserved for reported loss.
Fast checks can trigger standby copies immediately, but two ordinary
retry intervals must pass without proof before a live path is declared
stalled. Expiry, interface removal and measured quality remain separate
reasons to move.
When the route recently passed the same full size, size probing requires
three failed large checks with successful small controls before splitting.
An unverified size still needs only two failures.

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
