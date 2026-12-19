# Xtrim for Android

The Android preview shares the [iPhone Flutter project](../README.md), including
its dashboard, assets, tests and pinned AXIS revision. The historical Flutter
root is `platforms/ios`. Java handles Android consent, the foreground VPN
service and the existing Flutter channel. The AXIS C worker reads and writes
the Android TUN descriptor directly. No third-party VPN plugin is required.

## Build

Use Flutter 3.41.9, JDK 17, Android SDK 36 and the NDK version declared in
[app/build.gradle.kts](app/build.gradle.kts) on macOS or Linux. Android 9
or later is required for bionic's `getentropy` (API 28). The native AXIS core
requires AES and PMULL on ARM64 or AES-NI and PCLMULQDQ on x86_64. Android
must support 64-bit apps. There is no 32-bit ARM or x86 build.
The first build downloads and verifies the same native sources as iOS.

From `platforms/ios` run

```sh
flutter pub get --enforce-lockfile
dart analyze lib test
flutter test --no-pub
sh android/apks.sh
```

The script checks three standalone APKs in `build/app/outputs/flutter-apk/`.

| APK | Supported Android ABIs |
| --- | --- |
| `app-release.apk` (universal) | arm64-v8a and x86_64 |
| `app-arm64-v8a-release.apk` | arm64-v8a |
| `app-x86_64-release.apk` | x86_64 |

Sign all three with the same key before distribution. Keep the key outside
the repository. All APKs use the shared version code so sideloaded updates
can switch between universal and single-ABI packages without clearing data.
For development use `flutter run` on a supported device.

## Connection checks

1. Follow the [administrator setup](../README.md#first-connection) with the
   matching AXIS CLI. Start with one reachable managed format 7 network.
   Decline the Android VPN prompt, retry with the invitation and approve.
   The invitation must not appear in notifications or saved VPN settings.
2. Start the administrator node. Verify an authenticated peer and real
   bidirectional member traffic, then repeat with Xtrim in the background.
   Disconnect, close the app, reopen and reconnect without another invitation.
   A saved identity lives in private storage excluded from backups. Clearing
   app data or uninstalling removes it.
3. With a [signed exit](../README.md#exit-nodes), test a destination and
   DNS name reachable only through it. The exit takes IPv4 and system DNS.
   IPv6 stays local. Xtrim's own sockets stay outside the VPN to prevent loops.
   Reconnecting briefly removes VPN routes. Always-on VPN is disabled.
4. Withdraw the exit role while connected. Verify that the test destination
   becomes unreachable and the default route remains captured until the user
   clears the selection in **我的网络**. Check member traffic again.

## Automatic guard and Purity

After joining, open **设置** to enable **自动守护**. A matching Wi-Fi name
disconnects the VPN. Other networks, including unknown names, request a
connection. An empty list trusts nothing. Android requires precise location
permission and location services for Wi-Fi names. Xtrim only asks when
enabling a nonempty list. Matching is local. A name cannot authenticate a
network. Disable automatic control before changing exits manually.

With automatic guard off, open an authorized online exit and choose
**开启纯良并重连**. Purity ignores the saved Wi-Fi list, keeps the selected
exit pinned, routes IPv4 and system DNS through it, and leaves Android's IPv6
block in effect. With the tunnel up, withdrawing the role keeps the default
route captured without forwarding to another exit. **纯良设置 → 退出纯良并断开**
returns to manual control and retains the list.

Both modes use the foreground VPN service and request restart after boot
or update when VPN consent is still valid. Android system lockdown is not
enabled. The app excludes its own transport. Boot, reconnection, a stopped
service or loss of authorization can leave traffic outside the VPN. If a
saved rule is inactive, reopen settings to restore it. Device-specific
background limits and location restrictions can affect automatic behavior.

## Preview coverage

On an Android 15 ARM64 emulator, installing the universal APK over the ARM64
APK and switching back preserved the enrolled identity. Each manual reconnect
restored two-way member traffic. The first probes during reconnection to the
universal build timed out. The x86_64 build has passed packaging checks only.

Android 15 ARM64 emulation covered admission, two-way member packets,
guard with an empty list, switching between trusted Wi-Fi and simulated
mobile data in the background, and manual control. Purity tests covered
DNS and IPv4 to a controlled destination, the IPv6 unreachable route,
withdrawal, restoration and exit. After reboot, an early DNS query failed
before the peer reconnected. Later queries succeeded. The cellular test
checked VPN activation, not peer traffic across a real carrier network.

Android 9 ARM64 emulation covered launch, settings, consent and invalid
input only. Physical devices, actual IPv6 traffic and long background
sessions remain open. A prior run after clearing data and enrolling again
at the same address stalled until the administrator revoked the previous
identity. The cause is unconfirmed.
