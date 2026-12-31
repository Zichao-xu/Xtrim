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

## Local background trials

On iOS and Android, **设置 → 背景** chooses 原版 (default), 折返 or 风与界面.
简洁外观 hides the background and keeps the previous choice for when it
is turned off. The setting stays on this device. 折返 follows system
brightness. 风与界面 keeps the light mint palette.

Both drawings run from the bundled files in `assets/motion/`. The overlay
and navigation are the live Flutter pages. The renderer receives page state,
available space, accessibility and lifecycle flags, and two rate levels from
0 to 8. It receives no addresses, names, Wi-Fi identifiers or traffic content.
Each renderer combines layout changes with the next animation frame, targeting
60 frames per second. It sends pressure changes to visible title and action
surfaces without a polling timer. Reduce Motion freezes the drawing. Leaving
the app suspends it.

Check both choices, the original and the plain look with `flutter test`.
For a clean iOS simulator, target `test/motion_flow.dart` in the debug build
and launch with `-joined YES`. The smoke test navigates settings, guard,
network information and home using each live renderer. It does not start
a tunnel. Use the default `lib/main.dart` entry point for delivery.

For frame pacing, record **Animation Hitches** on the same physical phone
and dashboard state before and after a change. Compare successive display
times for the WebKit GPU surface, including the 95th percentile and longest
interval. Flutter can skip frames when a reflection stays still.

## Larger windows and controllers

Join with an invitation or reconnect with the saved identity. Once connected,
the dashboard shows the current rates, the exit and the devices. Details, exits
and settings open as full pages. Back returns to the list.

On iPad and Android tablets, wide landscape windows keep the device list on the
left and show the selected device on the right. Portrait and narrow windows
keep a single column. TV keeps a single column and returns focus to the
selected device.

The dashboard accepts touch, keyboard and directional input. The arrow keys
move between controls. On TV, Left goes from the list to the connection switch
and Right from there to settings. Enter or A activates the selected control.
Escape or B closes the current page. With a single-line field focused, Up and
Down leave it and the keyboard's Next action moves to the next control. Enter
text with the system or an external keyboard.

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

After joining, open **设置 → 自动守护**, add trusted Wi-Fi names and
turn the switch on. Each change applies at once. The feature defaults to off. iOS evaluates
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

Use Flutter 3.41.9 and Xcode with the iOS SDK. The extension is built from
this repository's [Mesh](../../mesh/native), the
[iOS adapter](../../mesh/ios/README.md) and the AXIS revision in
[axis.sh](../../axis.sh), the same sources as the `xtrim` program. The first
build needs network access. From `platforms/ios` run

```sh
flutter pub get
dart analyze lib test
flutter test
flutter build ios --release --no-codesign
sh ios/export.sh
```

AirDrop `build/Xtrim-Mesh-<version>.zip`. Extract the single IPA on the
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

Two phones need no computer. On the first tap **开始使用**, then
**是，从这台开始**. It creates the network, connects and holds the
administrator key. Tap **添加设备** and send the code to the second
phone, which taps **不是，加入网络** and pastes it. The VPN extension
offers the code, so switching to another app keeps it valid. Going back
withdraws it. A code works once, for ten minutes. If the second phone
loses the reply, it can join again with a new code.

- Only the founding device can invite. The key stays in its keychain and
  in private storage excluded from backup. Removing the app loses it,
  and nobody can invite to that network any more. A phone cannot
  remove a member yet.
- A television only joins, since it cannot pass a code on.
- An invitation from a phone needs a direct path between the two, on one
  LAN or through public discovery. It does not use another member as
  a [relay or redeemer](../../mesh/native/MANAGED.md).

To start from a computer instead, use the desktop app or a matching `xtrim`. Use the
existing network home if one exists. For a fresh test network only,
create a private home and protect the administrator password.

```sh
sudo xtrim mesh --home ./alice create ./initial
sudo xtrim mesh --home ./alice invite 300
```

Keep the invite command open. Privately transfer the single hex string to
Xtrim on the phone, choose to join, paste the invitation and approve the VPN and
local network prompts if shown. After admission run the administrator
node and leave it online.

```sh
sudo xtrim mesh --home ./alice connect
```

The VPN can be up while Xtrim is waiting for an authenticated peer.
Check the peer address, open a known service on that address and verify
the response. Disconnect and reconnect without another invitation.
Check background operation and switching between Wi-Fi and cellular
separately. Never publish an invitation, identity file or vault.

## Connection and exit reports

The shared C worker publishes the optional member fields `connection`,
`path` and `internet` described in the [control contract](../../docs/control-api.md#live-member-and-exit-state).
Use `connection` for local network loss, searching and confirmed contact.
Keep direct or relayed path details for connected members. Missing or
unknown evidence cannot establish that another device is offline.
The hosts pass them through the existing status channel. If background
delivery was scheduled, `notifiedExit` identifies that exit so resuming
does not show a second alert. The host requests notification permission
only for a connected, selected exit. Denial does not block VPN operation.
Manual selection, automatic guard and strict routing rules are unchanged.
Local notifications require system permission and can be silenced by the OS.

## Integration test

The traffic, status transport and provider tests live with the
[iOS adapter](../../mesh/ios/README.md#test). This app keeps only the Flutter
interface, the host bridge, signing and export. Test the bridge's guard rules
on macOS from `platforms/ios` with

```sh
mkdir -p build
clang -Wall -Werror -fobjc-arc -framework Foundation -framework NetworkExtension test/guard.m -o build/guard-test
build/guard-test
```
