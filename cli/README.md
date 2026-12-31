# Xtrim terminal client

Xtrim uses ML-DSA-44 for signed identity cards, ML-KEM-768 for pairing and session key establishment, and AES-256-GCM for traffic. Every peer pair needs its own authentication secret.

From an extracted Xtrim package, run `./xtrim` on macOS or Linux and `.\xtrim.exe` on Windows. Press **m** for actions and **q** on the dashboard to quit. Use `xtrim version` to check the build. Keep the entire extracted directory together. Windows driver instructions are in the bundled README.

## Form a network

The same three commands on Linux (including OpenWrt), macOS and Windows, as root or administrator ([D017](https://github.com/Zichao-xu/AXIS/blob/main/docs/kb/decisions/D017-one-way-to-form-a-network.md)):

```sh
xtrim create          # on the first device: a new network and its administrator passphrase
xtrim invite          # on that device: one single-use ticket line, valid 600 s; it waits for the recipient
xtrim join            # on the new device: paste the ticket line
```

`create` and `join` install one background service named `xtrim` that starts at boot, restarts when it stops and returns the terminal: a systemd unit, the OpenWrt procd service, a launchd daemon or a Windows service. Output goes to the system log (`xtrim logs`); `xtrim status` shows the tunnel, `xtrim down` and `xtrim up` stop and start it. Send the ticket privately. `xtrim invite SECONDS` chooses another lifetime.

An administrator signs roles with `xtrim mesh set-exit` and `xtrim mesh set-subnet`.
On a device, `xtrim exit MEMBER_IP` sends IPv4 and DNS through a signed exit
and `xtrim exit off` stops it. On an OpenWrt gateway run `xtrim gateway on`
once after `xtrim join` ([exits and gateway subnets](../mesh/native/README.md#exits-and-gateway-subnets)).

## Mesh on Linux, macOS and Windows

`xtrim peers` appends a connection description after the six signed
membership columns. `No local network` means no usable local interface.
`Unreachable` means no current path has been proved. Mesh keeps retrying. `Connected` includes
the direct or relay path. A stopped service leaves the state unknown.
Use `xtrim peers --json` for the optional `connection` and `path` fields.
Use `xtrim peers --brief` for a compact view of each member's address,
connection and name. In the terminal, press `m` and then uppercase `O`
to see the same information. The regular six-column identity data and
JSON format are unchanged.

Run `xtrim mesh` for usage and see the [Mesh guide](../mesh/native/README.md).
The dashboard menu verifies a signed network, connects Mesh in the
foreground and chooses this device's exit. On Windows keep `wintun.dll`
next to `xtrim.exe`. The bundled Windows driver is test-signed and requires test mode, which reduces system protection. Use it only on test machines.

## Build from source

Run `make` at the repository root. It fetches the pinned AXIS core and puts `xtrim` in `build/`, with the engine inside. Cross builds use Zig as the C compiler.

Reading status and starting a tunnel normally need administrator rights. Use trusted binaries and local configurations.

## Inspect a running tunnel

- `xtrim` opens the TUI when both stdin and stdout are terminals. A pipe or redirection on either side selects a single status snapshot. Use `xtrim --json` for JSON or `xtrim status` to list interfaces and peers in any terminal. Append an interface name to select one. Unix discovers local sockets. Windows discovers Mesh and installed tunnel services. For a foreground tunnel supply its configuration basename without the extension.
- `xtrim show`, `xtrim ip`, `xtrim paths`, `xtrim doctor`, `xtrim peer list` and `xtrim peer show KEY_PREFIX [IFACE]` use the same snapshot. Add `--json` for the full selected records, including per-interface errors. An unreadable interface produces a nonzero exit status. Handshake age describes a session, not a reachability check.
- `xtrim tui` refreshes every second. Use arrows or j/k to select or scroll, Enter for details, p for paths, b to return, r to refresh and q to exit. Rates use consecutive samples of the same interface and peer. Use `--no-color` or `NO_COLOR` to disable color. `xtrim watch` streams plain snapshots.
- `xtrim ping IP` invokes system ping using the OS route. `xtrim netcheck` looks up local UDP source addresses for known endpoints without sending probes. It cannot determine NAT type or remote reachability.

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
| M / O / C / L / E | Mesh commands, member connections, verify network, connect, choose exit |

The selected interface, peer key and first allowed host address are suggestions. Ctrl+U clears a field. Leave the interface blank to query every tunnel. J toggles JSON for supported queries. Installed services have separate names. Check the service name or file and type y then Enter to confirm changes. Only enter file paths for private keys.

The menu invokes the same local CLI with separate arguments. The editor, watch and foreground tunnel take over the terminal. Close the editor normally or press Ctrl+C to stop watch or a foreground tunnel. Other results appear in a scrollable view limited to 256 KiB.

## Manage a local profile

Upgrade both ends, drivers and installed services together, and check the release notes for profile compatibility. Bare keys and raw key flags are not accepted. When migrating from bare keys, create fresh profiles and copy only network settings. Keep each private profile on its own device. Never send a configuration or a private key file.

1. On A run `xtrim init a.conf`. On B run `xtrim init b.conf`. In the menu use **I**. Edit each profile with **e** or `xtrim config edit FILE`. Set `Address` to `10.77.0.1/32` on A and `10.77.0.2/32` on B. Set `ListenPort = 51820` on B.
2. Exchange only the two public cards. On both devices run `xtrim fingerprint a.conf.pub` and `xtrim fingerprint b.conf.pub` (**F**). Compare each full fingerprint with its owner over an independent trusted channel. Stop on a mismatch. Anyone can create a self-signed card.
3. On A only, run `xtrim pair a.conf b.conf.pub link.pair` (**P**). Send a copy of `link.pair` to B. Both sides must import the same file with **a** or the commands below. Replace the example endpoint with B's reachable address.

```sh
# On B
xtrim peer add b.conf a.conf.pub link.pair 10.77.0.1/32
xtrim config b.conf
xtrim up -f b.conf

# On A
xtrim peer add a.conf b.conf.pub link.pair 10.77.0.2/32 vpn.example.net:51820
xtrim config a.conf
xtrim up -f a.conf
```

Start tunnels with the required privileges. In another terminal run `xtrim ping 10.77.0.2` on A and inspect `xtrim show`. Stop foreground tunnels with Ctrl+C. Use `xtrim peer remove FILE PUBLIC_KEY` to remove a peer. Restart after edits. To rotate, remove the old peer on both devices and repeat pairing with a fresh file.

The engine verifies the ML-DSA-44 signature and pinned card at startup and opens the local ML-KEM-768 envelope. The resulting per-pair secret authenticates the Xtrim ML-KEM-768 handshake. Signatures stay offline. Network settings are local and outside the signature. Protect the profile against replacement. The preview hides secret fields and displays the stored peer fingerprint. The editor opens the original file.

`genkey FILE` writes a raw PQIdentity and its public card `FILE.pub`. Both `genkey` and `pubkey FILE` print the SHA3-256 node ID used in status and removal. Always use `fingerprint` for identity verification. `genpsk FILE` supplies an optional additional shared secret. Use the same value on both ends. New files use exclusive creation and Unix mode 0600. Use a private directory with restricted ACLs on Windows. Edit as the owner and avoid concurrent edits.

For an installed service use `xtrim up|down|restart|logs [SERVICE]`. The default name is `xtrim`. Supply the systemd unit stem, launchd system label, or Windows profile name. OpenWrt uses /etc/init.d/xtrim. On macOS, `xtrim down` unloads the ordinary network until the next start or boot. A [managed Mesh session](../docs/control-api.md#managed-mesh-on-macos) belongs to the control connection that requested it. Stop it in that controller before using the ordinary service. These commands do not install services.

## Verification

Run `sh test.sh` here. From the repository root run `python3 cli/pairing_test.py build/xtrim` for offline checks. Use `sudo python3 cli/smoke.py build/xtrim` on macOS or `sudo bash cli/traffic.sh build/xtrim` in a disposable Linux VM. The macOS test exercises real terminal input and restoration. The Linux test sends traffic in two isolated network namespaces.

Run `sudo python3 cli/actions_test.py build/xtrim` on an isolated Mac or disposable Linux systemd VM. It exercises the menu with a controlling terminal and temporary profiles. The Linux run creates and removes a temporary service.
