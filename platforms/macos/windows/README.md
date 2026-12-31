# Xtrim for Windows

Run the universal setup on a 64-bit Windows PC. It detects AMD64 or ARM64 and installs only the matching C engine, Wintun and WebView2 loader. Separate architecture installers use the same files and reject the wrong CPU.

Use Windows 10 or 11 with .NET Framework 4.8 on AMD64, or Windows 11 with .NET Framework 4.8.1 on ARM64. Install the [Microsoft Edge WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/) if the PC lacks it. The installers and desktop app currently require administrator approval. Local builds are unsigned.

Setup installs into Program Files and adds a Start menu shortcut. Open Xtrim to create or join a network. Enrollment registers the background service. Closing the window hides it in the tray. Quitting the app keeps the connection alive. Run setup over the existing installation. It closes the matching desktop app in the current session, including an unresponsive tray window. It leaves the service running. A running service picks up new binaries on its next start. Removing the app preserves network identity and a registered service.

## Shared desktop client

The Mac and Windows targets use the same Dart application and shared UI. The Windows build renders the Flutter web target in a local WebView2 window with packaged CanvasKit and Chinese fonts. The AnyCPU host supplies the tray, local names, Windows current-user data protection and a fixed list of Xtrim commands. There is no HTTP listener. The C command line program supplies control API 1 through a state snapshot, runs network operations and computes exit metrics.

## Build

1. On macOS or Linux, install the repository's Flutter and Zig versions plus ImageMagick, Python 3, curl and unzip. Run `sh platforms/macos/windows/prepare.sh` at the repository root. Its last line gives the staging directory.
2. On Windows run `compile.cmd` from that directory to build the managed host with the .NET Framework compiler. Return both the managed host and the installation helper to the staging directory.
3. With the host at `root/Xtrim.exe` in the complete staging directory, run `python3 package.py` with NSIS 3.13 on PATH. Verify the three Setup executables against SHA256SUMS.
4. On each Windows architecture check installation, launch, enrollment, connection, exit, score, tray, restart and uninstall. Verify a rejected architecture leaves no files. Run the shared Flutter tests in `platforms/macos` and `make test` at the root.

## Interactive freeze regression

Use an interactive Windows 11 desktop on a disposable AMD64 or ARM64 test
machine. Run from the Windows stage after compiling. Use a fresh stage with
no bin directory, choose the host architecture and run as a standard user.
The test redirects the CLI's network home to a new temporary directory.
It opens a visible test window and drives only that WebView2 instance.

```powershell
Copy-Item -Recurse "root\$env:PROCESSOR_ARCHITECTURE" root\bin
& "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /codepage:65001 /target:exe /platform:anycpu /main:WindowTest /out:root\WindowTest.exe /r:System.Web.Extensions.dll /r:System.Security.dll /r:root\Microsoft.Web.WebView2.Core.dll /r:root\Microsoft.Web.WebView2.WinForms.dll Xtrim.cs Release.cs WindowTest.cs
if ($LASTEXITCODE) { throw 'Test compilation failed' }
.\root\WindowTest.exe
if ($LASTEXITCODE) { throw 'Window regression failed' }
```

Each cycle opens Join, types Chinese text, an emoji and symbols, checks
the input and returns. The test also requires status refreshes after the
last interaction. The offline bundle must provide the same Roboto family
used by the web theme. WebView2 serves fallback glyphs from Windows fonts
on a separate reserved origin. The mapped UI origin serves static files
directly and cannot handle dynamic font requests.
