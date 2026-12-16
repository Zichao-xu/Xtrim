# AXIS terminal client

From an extracted AXIS package, run `./axis` on macOS or Linux and `.\axis.exe` on Windows. Press **m** for actions and **q** on the dashboard to quit. Use `axis version` to check the build. Keep both executables together. Windows driver instructions are in the bundled README.

## Build from source

Build the optional application separately. The Go toolchain and terminal dependencies stay out of the tunnel, drivers and protocol library.

```sh
cd app
go build -trimpath -ldflags="-s -w" -o ../core/build/axis .
cd ../core/build
./axis help
./axis
./axis status
```

Use a recent local `axis-tun` with status support. Administrator access is normally required to read status or start a tunnel. Foreground startup looks for a sibling `axis-tun` first, then searches PATH. Use trusted binaries and local configurations.

## Inspect a running tunnel

- `axis` opens the TUI when both stdin and stdout are terminals. A pipe or redirection on either side selects a single status snapshot. Use `axis --json` for JSON or `axis status` to list interfaces and peers in any terminal. Append an interface name to select one. Unix discovers local sockets. Windows enumerates installed tunnel services; for a foreground tunnel supply its configuration basename without the extension.
- `axis show`, `axis ip`, `axis paths`, `axis doctor`, `axis peer list` and `axis peer show KEY_PREFIX [IFACE]` use the same snapshot. Add `--json` for the full selected records, including per-interface errors. An unreadable interface produces a nonzero exit status. Handshake age describes a session, not a reachability check.
- `axis tui` refreshes every second. Use arrows or j/k to select or scroll, Enter for details, p for paths, b to return, r to refresh and q to exit. Rates use consecutive samples of the same interface and peer. Use `--no-color` or `NO_COLOR` to disable color. `axis watch` streams plain snapshots.
- `axis ping IP` invokes system ping using the OS route. `axis netcheck` looks up local UDP source addresses for known endpoints without sending probes. It cannot determine NAT type or remote reachability.

## Actions in the terminal

Press `m` on the dashboard or in a peer view, even when no tunnel is running. Choose an action with the arrow keys and Enter, or press its case-sensitive shortcut inside the menu. Press Esc to cancel or return. Use j/k to scroll results and Enter to return to the menu.

| Keys | Actions in order |
| --- | --- |
| s / v / i / p / w | Status, full details, addresses, paths, watch |
| t / n / d / l | Ping, local UDP route check, diagnostics, service logs |
| u / x / r / f | Start, stop, restart, run a foreground tunnel |
| o / h / a / z | List, inspect, add, remove peers |
| c / e / I | Preview, edit, initialize configuration |
| g / y / G | Generate private key, read public key, generate preshared key |
| V / ? | Version, help |

The selected interface, peer key and first allowed host address are suggestions. Ctrl+U clears a field. Leave the interface blank to query every tunnel. J toggles JSON for supported queries. Installed services have separate names. Check the service name or file and type y then Enter to confirm changes. Only enter file paths for private keys.

The menu invokes the same local CLI with separate arguments. The editor, watch and foreground tunnel take over the terminal. Close the editor normally or press Ctrl+C to stop watch or a foreground tunnel. Other results appear in a scrollable view limited to 256 KiB.

## Manage a local profile

```sh
axis init example.conf
axis config edit example.conf
axis peer add example.conf PUBLIC_KEY 192.0.2.2/32 HOST:PORT
axis config example.conf
axis up -f example.conf
```

Set Address in the editor. Use an actual peer public key and endpoint. The endpoint is optional for a responder. Stop the foreground process with Ctrl+C. `axis peer remove FILE PUBLIC_KEY` removes a peer section. Changes take effect at next start. The current status transport is read-only. No live reload, membership or relay control is implemented.

`genkey FILE` creates a private key and prints its public key. `pubkey FILE` derives the public key. `genpsk FILE` writes a shared key. New secrets use exclusive creation and Unix mode 0600. Use a private directory with restricted ACLs on Windows. Edit files as their owner. Peer edits replace the file via a temporary file in the same directory. Avoid concurrent edits. The preview hides private and preshared keys. The editor opens the original file.

For an installed service use `axis up|down|restart|logs [SERVICE]`. The default name is `axis`. Supply the systemd unit stem, launchd system label, or Windows profile name. OpenWrt uses /etc/init.d/axis. On macOS, down sends SIGTERM and KeepAlive may relaunch the job. Logs there query the last ten minutes of unified logs for all axis-tun processes. These commands do not install services.

## Verification

Run `go test -race ./...` and `go vet ./...` here. From the repository root use `sudo python3 app/smoke.py core/build/axis` on macOS or `sudo bash app/traffic.sh core/build/axis` in a disposable Linux VM. Both need a sibling axis-tun. The macOS test exercises real terminal input and restoration. The Linux test sends traffic in two isolated network namespaces.

Run `sudo python3 app/actions_test.py core/build/axis` on an isolated Mac or disposable Linux systemd VM. It exercises the menu with a controlling terminal and temporary profiles. The Linux run creates and removes a temporary service.
