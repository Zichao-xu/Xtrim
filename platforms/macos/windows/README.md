# Xtrim for Windows

Run the universal setup on a 64-bit Windows PC. It detects AMD64 or ARM64 and installs only the matching C engine, Wintun and WebView2 loader. Separate architecture installers use the same files and reject the wrong CPU.

Use Windows 10 or 11 with .NET Framework 4.8 on AMD64, or Windows 11 with .NET Framework 4.8.1 on ARM64. Install the [Microsoft Edge WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/) if the PC lacks it. The installers and desktop app currently require administrator approval. Local builds are unsigned.

Setup installs into Program Files and adds a Start menu shortcut. Open Xtrim to create or join a network. Enrollment registers the background service. Closing the window hides it in the tray. Quitting the app keeps the connection alive. Disconnect and quit before upgrading. Removing the app preserves network identity and a registered service.

## Shared desktop client

The Mac and Windows targets use the same Dart application and shared UI. The Windows build renders the Flutter web target in a local WebView2 window with packaged CanvasKit and Chinese fonts. The AnyCPU host supplies the tray, local names, Windows current-user data protection and a fixed list of Xtrim commands. There is no HTTP listener. The C command line program supplies control API 1 through a state snapshot, runs network operations and computes exit metrics.

## Build

1. On macOS or Linux, install the repository's Flutter and Zig versions plus ImageMagick, Python 3, curl and unzip. Run `sh platforms/macos/windows/prepare.sh` at the repository root. Its last line gives the staging directory.
2. On Windows run `compile.cmd` from that directory to build the managed host with the .NET Framework compiler. Only the command file, source, manifest, icon and two WebView2 managed assemblies under `root` are needed on this builder.
3. With the host at `root/Xtrim.exe` in the complete staging directory, run `python3 package.py` with NSIS 3.13 on PATH. Verify the three Setup executables against SHA256SUMS.
4. On each Windows architecture check installation, launch, enrollment, connection, exit, score, tray, restart and uninstall. Verify a rejected architecture leaves no files. Run the shared Flutter tests in `platforms/macos` and `make test` at the root.
