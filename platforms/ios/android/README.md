# Xtrim for Android

The Android preview shares the [iPhone Flutter project](../README.md), including
its dashboard, assets, tests and pinned AXIS revision. The historical Flutter
root is `platforms/ios`. Java handles Android consent, the foreground VPN
service and the existing Flutter channel. The AXIS C worker reads and writes
the Android TUN descriptor directly. No third-party VPN plugin is required.

## Build

Use Flutter 3.41.9, JDK 17, Android SDK 36 and the NDK version declared in
[app/build.gradle.kts](app/build.gradle.kts) on macOS or Linux. The target is
ARM64 with Android 9 or later. AXIS uses bionic's `getentropy` from API 28.
The first build downloads and verifies the same native sources as iOS.

From `platforms/ios` run

```sh
flutter pub get --enforce-lockfile
dart analyze lib test
flutter test --no-pub
flutter build apk --release --target-platform android-arm64 --no-pub
```

Sign the resulting `build/app/outputs/flutter-apk/app-release.apk` before
installing. Keep the signing key outside the repository and use the same
key for updates. For development use `flutter run` on an ARM64 device.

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

## Preview coverage

Android 15 ARM64 emulation passed admission, two-way member packets, short
background use, reconnect, exit routing, DNS and live withdrawal. After
clearing data and enrolling again at the same address, one run stalled until
the administrator revoked the previous identity. The cause is unconfirmed.
Android 9 ARM64 emulation covered launch, consent and invalid input only.
Physical devices, long background sessions and cellular handover remain open.
