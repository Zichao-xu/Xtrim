# AXIS terminal client

AXIS uses ML-DSA-44 for signed identity cards, ML-KEM-768 for pairing and session key establishment, and AES-256-GCM for traffic. Every peer pair needs its own authentication secret.

From an extracted AXIS package, run `./axis` on macOS or Linux and `.\axis.exe` on Windows. Press **m** for actions and **q** on the dashboard to quit. Use `axis version` to check the build. Keep the entire extracted directory together. Windows driver instructions are in the bundled README.

## Form a network

The same three commands on Linux (including OpenWrt), macOS and Windows, as root or administrator ([D017](../docs/kb/decisions/D017-one-way-to-form-a-network.md)):

```sh
axis create          # on the first device: a new network and its administrator passphrase
axis invite          # on that device: one single-use ticket line, valid 600 s; it waits for the recipient
axis join            # on the new device: paste the ticket line
```

`create` and `join` install one background service named `axis` that starts at boot, restarts when it stops and returns the terminal: a systemd unit, the OpenWrt procd service, a launchd daemon or a Windows service. Output goes to the system log (`axis logs`); `axis status` shows the tunnel, `axis down` and `axis up` stop and start it. Send the ticket privately. `axis invite SECONDS` chooses another lifetime.

## Mesh on Linux, macOS and Windows

Run `axis mesh` for usage. In the [Mesh guide](../mesh/native/README.md),
replace `./axis-mesh` with `./axis mesh` when using the bundled CLI.
The dashboard menu includes member and hub cards, signing, verification,
one Connect Mesh action and the optional hub. In Connect Mesh, leave the member relay field blank for the default, enter a trusted member IP for backup or enter `share` to volunteer. Use `axis connect` for
[direct addresses, LAN discovery and member seeds](../mesh/native/README.md#connect-members). Enter one card path at a time,
then submit an empty answer to finish the list. Verify the administrator
key independently before joining. Keep the private engine under `lib` on Unix. On Windows keep `axis-mesh.exe` and `wintun.dll` next to `axis.exe`.

## Build from source

Use `make` at the repository root for the local bundle. For a standalone client without Mesh, build the application separately. The terminal is C and uses the existing engine for identity and pairing operations. Cross builds use Zig as the C compiler.

```sh
make -C core build/axis-tun
cd app
sh build.sh ../core/build/axis
cd ../core/build
./axis help
./axis
./axis status
```

Use a recent local `axis-tun` with status support. Administrator access is normally required to read status or start a tunnel. Keep the matching engine beside the client and update installed services separately. Use trusted binaries and local configurations.

## Inspect a running tunnel

- `axis` opens the TUI when both stdin and stdout are terminals. A pipe or redirection on either side selects a single status snapshot. Use `axis --json` for JSON or `axis status` to list interfaces and peers in any terminal. Append an interface name to select one. Unix discovers local sockets. Windows discovers Mesh and installed tunnel services. For a foreground tunnel supply its configuration basename without the extension.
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
| o / h / F / P / a / z | List, inspect, fingerprint a card, create a pair, add, remove |
| c / e / I | Preview, edit, initialize configuration |
| g / y / G | Generate private key, read public key, generate preshared key |
| V / ? | Version, help |

The selected interface, peer key and first allowed host address are suggestions. Ctrl+U clears a field. Leave the interface blank to query every tunnel. J toggles JSON for supported queries. Installed services have separate names. Check the service name or file and type y then Enter to confirm changes. Only enter file paths for private keys.

The menu invokes the same local CLI with separate arguments. The editor, watch and foreground tunnel take over the terminal. Close the editor normally or press Ctrl+C to stop watch or a foreground tunnel. Other results appear in a scrollable view limited to 256 KiB.

## Manage a local profile

Upgrade both ends, drivers and installed services together, and check the release notes for profile compatibility. Bare keys and raw key flags are not accepted. When migrating from bare keys, create fresh profiles and copy only network settings. Keep each private profile on its own device. Never send a configuration or a private key file.

1. On A run `axis init a.conf`. On B run `axis init b.conf`. In the menu use **I**. Edit each profile with **e** or `axis config edit FILE`. Set `Address` to `10.77.0.1/32` on A and `10.77.0.2/32` on B. Set `ListenPort = 51820` on B.
2. Exchange only the two public cards. On both devices run `axis fingerprint a.conf.pub` and `axis fingerprint b.conf.pub` (**F**). Compare each full fingerprint with its owner over an independent trusted channel. Stop on a mismatch. Anyone can create a self-signed card.
3. On A only, run `axis pair a.conf b.conf.pub link.pair` (**P**). Send a copy of `link.pair` to B. Both sides must import the same file with **a** or the commands below. Replace the example endpoint with B's reachable address.

```sh
# On B
axis peer add b.conf a.conf.pub link.pair 10.77.0.1/32
axis config b.conf
axis up -f b.conf

# On A
axis peer add a.conf b.conf.pub link.pair 10.77.0.2/32 vpn.example.net:51820
axis config a.conf
axis up -f a.conf
```

Start tunnels with the required privileges. In another terminal run `axis ping 10.77.0.2` on A and inspect `axis show`. Stop foreground tunnels with Ctrl+C. Use `axis peer remove FILE PUBLIC_KEY` to remove a peer. Restart after edits. To rotate, remove the old peer on both devices and repeat pairing with a fresh file.

The engine verifies the ML-DSA-44 signature and pinned card at startup and opens the local ML-KEM-768 envelope. The resulting per-pair secret authenticates the AXIS ML-KEM-768 handshake. Signatures stay offline. Network settings are local and outside the signature. Protect the profile against replacement. The preview hides secret fields and displays the stored peer fingerprint. The editor opens the original file.

`genkey FILE` writes a raw PQIdentity and its public card `FILE.pub`. Both `genkey` and `pubkey FILE` print the SHA3-256 node ID used in status and removal. Always use `fingerprint` for identity verification. `genpsk FILE` supplies an optional additional shared secret. Use the same value on both ends. New files use exclusive creation and Unix mode 0600. Use a private directory with restricted ACLs on Windows. Edit as the owner and avoid concurrent edits.

For an installed service use `axis up|down|restart|logs [SERVICE]`. The default name is `axis`. Supply the systemd unit stem, launchd system label, or Windows profile name. OpenWrt uses /etc/init.d/axis-mesh. On macOS, down sends SIGTERM and KeepAlive may relaunch the job. Logs there query the last ten minutes of unified logs for all axis-tun processes. These commands do not install services.

## Verification

Run `sh test.sh` here. On macOS this includes the signed engine updater. From the repository root run `python3 app/pairing_test.py core/build/axis` for offline checks. Use `sudo python3 app/smoke.py core/build/axis` on macOS or `sudo bash app/traffic.sh core/build/axis` in a disposable Linux VM. Both need a sibling axis-tun. The macOS test exercises real terminal input and restoration. The Linux test sends traffic in two isolated network namespaces.

Run `sudo python3 app/actions_test.py core/build/axis` on an isolated Mac or disposable Linux systemd VM. It exercises the menu with a controlling terminal and temporary profiles. The Linux run creates and removes a temporary service.
