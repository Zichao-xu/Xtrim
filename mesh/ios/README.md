# AXIS for iOS

The iOS adapter runs native Mesh and AXIS inside a Network Extension packet
tunnel provider. It handles one managed format 7 network and routes only
signed IPv4 member addresses and the signed subnets behind them unless the
user selects an authorized
[exit](../../mesh/native/MANAGED.md#exit-and-subnet-authorization).

- `flow.c`, `flow.h` and `inner.h` connect the Mesh poll loop to one packet interface.
- `AxisTunnel.m` is the `NEPacketTunnelProvider`.
- `AxisStatus.h` is the authenticated loopback status transport shared by the
  provider and the host app.
- `build.sh` fetches AXIS and compiles it with Mesh and the adapter into one
  relocatable object for Xcode, or a Linux test harness.

[Xtrim for iPhone](https://github.com/Zichao-xu/Xtrim/tree/main/platforms/ios)
owns the app, its Flutter interface, signing and export. It builds this
directory with the AXIS revision in [axis.sh](../../axis.sh).

## Test

Run the status transport and provider serialization tests on macOS from the
repository root.

```sh
out=$(mktemp -d)
clang -Wall -Wextra -Werror -fobjc-arc -framework Foundation mesh/ios/tests/status.m -o "$out/status-test"
"$out/status-test"
clang -Os -Werror -fobjc-arc -Imesh/ios -framework Foundation -framework NetworkExtension mesh/ios/tests/report.m -o "$out/report-test"
"$out/report-test"
```

For the traffic test, build the Linux arm64 CLI with
`sh cli/build.sh linux aarch64 build/xtrim` and the provider harness with
`sh mesh/ios/build.sh "$out" linux`. In a disposable Linux
arm64 guest with TUN, iproute2, ping, UTS namespaces, nsenter, iptables and
tc with sch_netem, run as root

```sh
sh mesh/ios/tests/traffic.sh "$PWD/build/xtrim" "$out/flow-test"
```

TUN substitutes for the Apple packet interface. The test covers invalid
input, admission, bidirectional traffic, restart and recovery, a gateway
subnet at home and away, exit forwarding, handover, packet feedback, offline accounting, exit withdrawal
and revocation.
It also checks the member connection field while interrupting member
notices, removing the local uplink and bringing it back. Loss of a
member path must not generate an exit Internet failure.
