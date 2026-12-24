# Xtrim for iPhone and iPad

The [Android preview](android/README.md) builds from this same Flutter project.

The shared Flutter dashboard controls an iOS packet tunnel. Native Mesh
accepts a private invitation and verifies the signed roster. AXIS handles
the authenticated connection. The extension stores its identity in its
private Application Support directory, excluded from backup. The app
does not save the invitation in the VPN configuration.

Use matching AXIS clients. Recreate networks signed before the subnet field
was added, then join with a new invitation.

This build supports one managed format 7 network. By default it routes
only IPv4 member addresses. It can use one signed exit at a time. Public discovery is off by default.
Start with reachable peers on the same LAN. Physical iPhone admission passed on build 0.1.1 (2). Status and LAN traffic passed on 0.1.4 (5).
Build 0.1.9 (10) displayed live peer hostnames on an iPhone. Paired
members share system hostnames inside the tunnel. Names are labels only.
Long-running background and cellular performance need further testing.

## Larger windows and controllers

Join with an invitation or reconnect with the saved identity. Once connected,
the dashboard shows the exit picker above the devices. A phone opens device
details on a separate page. Back returns to the list. Settings groups network
information and protection controls.

On iPad and Android tablets, wide landscape windows keep the list on the
right. Selecting a device replaces the controls on the left with its details.
Portrait and narrow windows keep a single column. TV uses a dialog and
returns focus to the selected device.

The dashboard accepts touch, keyboard and directional input. In the two-column
layout, Right moves from the connection controls to the first device. Up and
Down move through the list, Left returns to the connection action. Enter or A
activates the selected control. Escape or B closes the current page. With a
single-line field focused, Up and Down leave it and the keyboard's Next action
moves to the next control. Enter text with the system or an external keyboard.

On iOS and iPadOS, the system Game Controller framework supplies the D-pad,
left stick and A/B button presses. Compact controllers use A/X. The iOS build
does not target tvOS.

## Exit nodes

Grant the role on the administrator device with a matching AXIS build.
For example, use `axis mesh --home ./alice set-exit 10.77.0.1 192.0.2.1`
with the member address and its reachable outer IPv4 address. Configure
forwarding, NAT or return routes and DNS on the gateway. Only an authorized online device can be selected.
Choose it in **出口节点** or tap **设为出口节点并重连** in its details. IPv4 and system DNS now use that
member. IPv6 stays local. Local routes and OS exceptions can take precedence.
Switching reconnects the VPN. Traffic can use local routes during that gap.
The choice is pinned to a node ID in the VPN configuration. While the VPN is up,
an unavailable or withdrawn exit does not fall back to another member.
Open **出口节点** and tap **不使用出口** to clear a stale selection.

## Purity (纯良模式)

On an unmanaged iPhone, disable automatic control, then open an online
authorized exit and choose **开启纯良并重连**. The switch restarts the VPN.
Keep Xtrim in front until the new session reports its exit. The interval
before the new VPN starts is unprotected. Purity is opt-in.

Purity requests [full-tunnel routing](https://developer.apple.com/documentation/networkextension/routing-your-vpn-network-traffic)
with `includeAllNetworks` and an unconditional On Demand connect rule.
It suspends Wi-Fi exceptions and disables the optional local, push, cellular
and device exclusions where available. Local services and notifications
may stop working. All ordinary IPv4 destinations, including domestic ones,
and system DNS use the same selected exit. AXIS has no IPv6 forwarding here.
No alternate exit or direct fallback is configured when the exit disappears.
The dashboard checks the saved policy and a fresh authenticated tunnel report.
It cannot certify packet delivery or absence of leaks.

Use **纯良设置 → 退出纯良并断开** to disable On Demand and disconnect.
The trusted list is retained for manual reactivation of automatic control.
A disabled VPN cannot protect traffic. iOS retains system exceptions.

Before acceptance on a physical device, compare IPv4, IPv6 and DNS at a
controlled destination and on the physical link. Test existing and new
connections with exit loss, revocation, recovery, Wi-Fi/cellular handover,
sleep, extension termination and a manual disconnect. Check a previously
trusted SSID, LAN access, notifications and reactivation of ordinary guard.
Verify IPv6 cannot bypass the exit. These checks are pending.

## Automatic VPN

After joining, open **设置 → 自动守护**, enter a trusted Wi-Fi name and
save with the switch on. The feature defaults to off. iOS evaluates
[VPN On Demand rules](https://developer.apple.com/documentation/networkextension/neondemandrule)
in order. A listed Wi-Fi name disconnects the tunnel. All other networks
request a connection using the saved exit choice. An empty list trusts
nothing. Names alone cannot distinguish networks with the same SSID.
Disable automatic control before manually connecting or switching exits.
There is no traffic blocking during transitions.

For device acceptance, test both directions between a listed Wi-Fi and
cellular, then an unlisted Wi-Fi, with the app in the background. Check
system VPN status, member traffic and the selected exit after reconnecting.

## Core updates

The iOS build compiles the packet extension from the same native
sources and records the pinned AXIS revision. See **设置**.
Signed roster changes apply while connected. Native code is part of the signed
extension. Re-sign both targets with the same identity and install in place
to update it. Keep the previous signed package for rollback. The macOS engine
cache cannot run an iOS packet extension.

## Build and sign

Use Flutter 3.41.9, Xcode with the iOS SDK, and the pinned dependencies
from AXIS. The build runs `vendor/fetch-axis.sh` to verify and unpack
the pinned [AXIS source](https://github.com/Zichao-xu/AXIS/commit/27d9cab34370731164d9ef5b4e168d111dfdba33).
The app uses its native iOS adapter and Mesh implementation directly.
See [the AXIS license](vendor/AXIS-LICENSE). The first build
needs network access. From `platforms/ios` run

```sh
sh vendor/fetch-axis.sh
flutter pub get
dart analyze lib test
flutter test
flutter build ios --release --no-codesign
sh ios/export.sh
```

AirDrop `build/Xtrim-Mesh-0.1.14.zip`. Extract the single IPA on the
iPhone, then open it in the signing app. The local ad hoc
signatures preserve the entitlement templates. For installation sign
both the host and the embedded AxisTunnel.appex with compatible profiles
on the same team. Both need the Network Extension permission for
`packet-tunnel-provider`. Keep the extension identifier under the host
identifier. The app reads the installed extension identifier at runtime.

For an in-place update from 0.1.2, disconnect and reconnect once. The app
sets up a new local status capability during VPN configuration. The
provider listens only on IPv4 loopback. Both messages are authenticated
using CommonCrypto and the response must match the current poll. The
status key is independent of all Mesh credentials. The status path never
accepts route changes or administrative commands.

## First connection

On an administrator machine use a matching native AXIS CLI. Use the
existing network home if one exists. For a fresh test network only,
create a private home and protect the administrator password.

```sh
sudo axis mesh --home ./alice create ./initial
sudo axis mesh --home ./alice invite 300
```

Keep the invite command open. Privately transfer the single hex string to
Xtrim, tap the join button, paste the invitation and approve the VPN and
local network prompts if shown. After admission run the administrator
node and leave it online.

```sh
sudo axis mesh --home ./alice connect
```

The VPN can be up while Xtrim is waiting for an authenticated peer.
Check the peer address, open a known service on that address and verify
the response. Disconnect and reconnect without another invitation.
Check background operation and switching between Wi-Fi and cellular
separately. Never publish an invitation, identity file or vault.

## Integration test

Run `sh vendor/fetch-axis.sh` first. Build the Linux arm64 CLI with `sh vendor/axis/mesh/native/build.sh aarch64-linux-musl`
and the provider harness with `sh native/build.sh "$PWD/build/lab" linux`
from `platforms/ios`. In a disposable Linux arm64 guest with TUN,
iproute2 and ping, run as root

```sh
sh vendor/axis/platform/ios/tests/traffic.sh "$PWD/vendor/axis/mesh/native/build/pq/aarch64-linux-musl/axis-mesh" "$PWD/build/lab/flow-test"
```

The guest substitutes TUN for the Apple packet interface. The test covers
invalid input, live admission, bidirectional traffic, same-process restart,
fresh-process recovery, opt-in forwarding through a third namespace,
private-to-public handover, prevention of packet feedback, offline
accounting, live exit withdrawal and member revocation. It requires
UTS namespaces, nsenter, iptables and Linux tc with sch_netem for the 500 ms delay regression.

The packet tunnel provider, status transport and their tests live in
AXIS [`platform/ios`](https://github.com/Zichao-xu/AXIS/tree/main/platform/ios).
This app keeps only the Flutter interface, the host bridge, signing and export.
Run the status transport and provider serialization tests on macOS from `platforms/ios` with

```sh
mkdir -p build
clang -Wall -Werror -fobjc-arc -framework Foundation -framework NetworkExtension test/guard.m -o build/guard-test
build/guard-test
clang -Wall -Wextra -Werror -fobjc-arc -framework Foundation vendor/axis/platform/ios/tests/status.m -o build/status-test
build/status-test
clang -Os -Werror -fobjc-arc -Ivendor/axis/platform/ios -framework Foundation -framework NetworkExtension vendor/axis/platform/ios/tests/report.m -o build/report-test
build/report-test
```
