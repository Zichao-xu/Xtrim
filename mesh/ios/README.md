# AXIS for iOS

The iOS adapter runs native Mesh and AXIS inside a Network Extension packet
tunnel provider. It handles one managed format 7 network and routes only
signed IPv4 member addresses unless the user selects an authorized
[exit](../../mesh/native/MANAGED.md#exit-and-subnet-authorization).

- `flow.c`, `flow.h` and `inner.h` connect the Mesh poll loop to one packet interface.
- `AxisTunnel.m` is the `NEPacketTunnelProvider`.
- `AxisStatus.h` is the authenticated loopback status transport shared by the
  provider and the host app.
- `build.sh` compiles Mesh, AXIS and the adapter into one relocatable object for
  Xcode, or a Linux test harness.

[Xtrim for iPhone](https://github.com/Zichao-xu/Xtrim/tree/main/platforms/ios)
owns the app, its Flutter interface, signing and export. It builds this
directory from a pinned AXIS revision.

## Test

Run the status transport and provider serialization tests on macOS from the
repository root.

```sh
out=$(mktemp -d)
clang -Wall -Wextra -Werror -fobjc-arc -framework Foundation platform/ios/tests/status.m -o "$out/status-test"
"$out/status-test"
clang -Os -Werror -fobjc-arc -Iplatform/ios -framework Foundation -framework NetworkExtension platform/ios/tests/report.m -o "$out/report-test"
"$out/report-test"
```

For the traffic test, build the Linux arm64 CLI with
`sh mesh/native/build.sh aarch64-linux-musl` and the provider harness with
`sh platform/ios/build.sh "$out" linux`. In a disposable Linux
arm64 guest with TUN, iproute2, ping, UTS namespaces, nsenter, iptables and
tc with sch_netem, run as root

```sh
sh platform/ios/tests/traffic.sh "$PWD/mesh/native/build/pq/aarch64-linux-musl/axis-mesh" "$out/flow-test"
```

TUN substitutes for the Apple packet interface. The test covers invalid
input, admission, bidirectional traffic, restart and recovery, exit
forwarding, handover, packet feedback, offline accounting, exit withdrawal
and revocation.
