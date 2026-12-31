# Control API of the macOS service

Use the installed `xtrim` program for membership, connection, routes and the chosen exit. The command line and the Mac app share one network service. The ordinary startup job survives closing an app. A controller can also ask Xtrim for a connection that lasts only while it holds a socket open.

The Mac app uses the Unix socket below. The [Windows app](../platforms/macos/windows/README.md) reads the same API 1 state object from `xtrim.exe state`. It invokes the installed Windows commands with private input on stdin. The Windows service manager reports whether the service is active. Linux and OpenWrt use the [command line](../cli/README.md).

## Connect

Installation sets up the control socket. Creating or joining a network sets up a separate startup job for the connection. A working control socket alone tells you nothing about whether that job is loaded.

Open the Unix stream socket `/var/run/xtrim.sock`. The caller must be root or in the `admin` group, checked by the system's peer credentials. No token is needed.

Send one request per connection, as two lines in UTF-8:

```text
REQUEST
SECRET
```

The second line is empty when the request takes no secret. Do not close your side: hanging up stops a request that is still running. The reply is text, and its last line is always `exit N`. `0` means success. If the connection ends without that line, the request was interrupted: read `state` again before retrying.

## Requests

| Request | Secret | Effect |
| --- | --- | --- |
| `state` | | One JSON object, see below |
| `create` | New passphrase | Create a network and start the service |
| `join` | Invitation | Join a network and start the service |
| `invite` | Passphrase | Print an invitation, then wait until it is used or expires. Hang up to cancel |
| `revoke IP` | Passphrase | Remove a member |
| `exit IP`, `exit off` | | Choose the exit of this Mac, or none. Reconnects, and starts a stopped service |
| `up`, `down` | | Start or stop the connection. A stopped one starts again at boot |

The additional requests below require a local root controller. Unknown requests fail with `unsupported request`. Only parse the documented machine replies.

## Managed Mesh on macOS

This optional extension requires `mesh_session` equal to 1 in `state`. Without it, ordinary clients keep working. A controller that requires this extension should prompt for an Xtrim update. Never start a private copy of Mesh as a fallback.

Both commands take the network ID and either a signed exit member ID or `off`. IDs are 64 lowercase hexadecimal characters. The second line is empty. Xtrim verifies the network and the member against its local roster.

| Request | Result |
| --- | --- |
| `select NETWORK MEMBER` | Save only. Use `off` to clear. Does not start, stop or reconnect, even when a session is active. |
| `session NETWORK MEMBER` | Start the saved choice on the kernel data path. Refuse a different saved choice, unavailable driver or conflicting owner. Never switch to userspace. |

The installed Xtrim control worker runs Mesh and owns its engine, routes and DNS. The socket itself ties the session to one controller.

1. A successful start writes `ready axisN` followed by a newline, with the actual interface number in place of N. This confirms the interface and signed member routes. Still check the target handshake and default routes. Exit DNS and routing can take longer.
2. Leave both directions open. Use separate `state` requests while connected. `network.exit` is the saved choice for the next start. A live session keeps the choice it opened with.
3. To stop, close the write side and keep reading. Xtrim runs teardown callbacks before the final `exit 0` and EOF. Wait for both before handing off. If the controller disappears, the same cleanup runs. A missing acknowledgement leaves the outcome unknown. Read fresh state before retrying.
4. A managed request can return `exit 1` for failure, `exit 2` for conflicting ownership or `exit 3` if the kernel extension cannot be loaded.

A managed session never installs a startup job. When it becomes ready, Xtrim moves an existing stopped network job out of LaunchDaemons. That job stays inactive across reboot, including while a controller is paused. An explicit ordinary start or restart restores the job. Xtrim refuses to overwrite conflicting files. A loaded ordinary service must be stopped first.

## State

```json
{"api": 1, "version": "dev", "running": true, "mesh_session": 1, "session_active": false,
 "network": {"format": 7, "network": "…", "admin": true, "exit": "",
             "members": [{"id": "…", "ip": "10.0.0.1", "name": "…", "self": true, "exit": false, "subnet": "-"}]},
 "tunnels": [{"interface": "axis0", "addresses": ["10.0.0.1/32"], "peers": []}]}
```

- `network` is `null` before `create` or `join`. Its `exit` is the chosen member's address or id, empty for none.
- Mac v66 adds `network.udp_port` for the local Mesh UDP socket and `network.discovery_tcp` for preset rendezvous hosts and ports. An empty list disables those TCP exceptions. These fields describe the outer transport. AXIS peer endpoints may be local bridges. Scope any permission to a live session and its physical uplink.
- `running` describes only the ordinary loaded job. A tunnel must also carry the local address for that job to be connected.
- `session_active` covers a managed session, including startup and teardown. Other clients should leave the connection alone and refresh. The ordinary job can be stopped throughout.
- If the service cannot list interfaces, the reply ends in a nonzero exit code without a state object. Mark the state unavailable and refresh before issuing commands. An empty list on a successful read means no tunnels were found.
- If only one tunnel cannot be read, the object still includes the membership and the other tunnels. The affected entry has an `error` string and the request still ends in `exit 0`. Treat that tunnel's status as unknown. The standalone CLI returns a nonzero exit code for the same partial read.
- If `running` is false but a healthy tunnel carries the local member’s address, another process may be managing the connection. Ask the user to disconnect it there before starting the service or changing the exit. Ignore unrelated addresses. This observation does not reserve the network for the caller.
- Fields can come in any order, and new ones can appear within the same `api`. Ignore what you do not know.

Read `state` periodically and after actions. Xtrim rejects conflicting requests without queuing them. Ordinary activation, changing the ordinary exit and installation exclude managed sessions. Only one session can hold the network at a time. Saving a choice is serialized separately so a controller can prepare the next connection before releasing the current one.

### Live member and exit state

The following optional fields are on each remote member in `network.members`.
They do not change the API version or the signed roster. Use the member ID
and the current network to associate a report with a selection.

| Field | Values | Meaning |
| --- | --- | --- |
| `path` | `direct`, `relay`, `recovering`, `unknown` | Mesh observes the authenticated member and the path used to reach it. No current evidence is distinct from losing a previously working path. |
| `connection` | `connected`, `no-uplink`, `searching`, `unknown` | A verified path, no usable local network interface, a local network with no verified path yet, or insufficient information. A LAN without Internet counts as a local network. None of these establishes that a remote device is powered off. |
| `internet` | `online`, `checking`, `offline`, `unknown` | A recent exit check succeeded, a check is in flight, repeated checks failed while the peer remained reachable, or there is insufficient evidence. Only the selected, still authorized member can have this field. |
| `exitMetrics` | object | Local measurements for the selected exit, when the running core supports them. Hide the score when the object is absent. |

The mobile VPN hosts use the same member fields in their status reports.
When present, `connection` takes precedence over cached handshakes,
latency and older path labels. Missing fields allow a legacy display.
Treat an unrecognized connection value as unknown. A missing local
interface must not trigger an exit internet warning.
Older services omit these fields. Unknown values must never cause an alert.
Show a fault only for `offline` on the selected reachable exit. A missing
sample cannot establish recovery. A fresh `online` result, changing the
selection, or disconnecting dismisses the warning. Leave the selection alone.
The control app must not run its own reachability checks or interpret
the tunnel's local loopback bridge as a direct connection.

The service publishes a change-only view inside its private home. Readers
require a live writer lock, matching network and roster revision. No service
or stale data means no live fields. See [exit checks](../mesh/native/MANAGED.md#on-demand-exit-checks).

### Exit measurements

The selected member can include `exitMetrics` with `schema` 2 on macOS,
Linux, iOS and Android. Hide unsupported schemas. The movable badge
shows the live state alongside the cumulative stability grade. Opening
it never schedules probes, changes routes or triggers notifications.

**Current state.** `observation` is online, offline, checking, no-uplink,
searching or unknown. `stateMs` measures the current run. A verdict expires
after at most `leaseMs` (15 seconds). An existing warning may last longer.
The core discards pre-loss observations when the local link or peer is lost.

**Recent connection quality.** The `minute` and `five` field prefixes cover
the last 60 and 300 elapsed seconds of this session, including pauses.
Each total in milliseconds is split into Online, Offline, Search, Local and
Other (checking or unknown). Outages and Searches count starts in that
window. The core clips intervals at the window boundaries. The `timeline`
samples the last minute once per second using `+`, `-`, `P`, `L`, `~` and `?`
for those states. A brief transition can fall between display samples.
Expiring a sample changes only these recent views.

**Cumulative stability.** Time is partitioned once. `assessedMs` equals
`onlineMs` + `offlineMs` + `unreachableMs`. Each contributes its percentage
of this total to `score`, `downLoss` and `searchLoss`, respectively. A missing
path while the local network is available reduces stability without
creating an internet outage. Repeated verdicts, relapses, duration
thresholds and successful packet counts have no extra weight. Values
are rounded independently to hundredths. A nonzero loss limits the
displayed grade to 99.99.

The grade and both losses are null until there is an internet verdict
with measured duration, at least one minute of scored time (`minMs`),
and more scored time than unknown and checking time combined.

| Field | Interpretation |
| --- | --- |
| `monitoredMs` | Scored time plus local link loss, unknown and checking time while monitoring this exit |
| `scoreCoverage` | Scored share of monitored time |
| `coverage` | Share of monitored time with an internet verdict |
| `availability` | Online share of time with an internet verdict |
| `incidents` / `failures` | Outages and distinct offline verdicts. Only an online verdict closes an outage |
| `peerDrops` | Starts of searches for the exit, including initial discovery |
| `relapses` | New outages within 60 seconds of a return to online in this session |

These are local observations. A search does not establish a failed user
request. Time outside active monitoring is excluded. `since` is the first
record's wall-clock time and cannot substitute for `monitoredMs`.

**Recovery evidence.** In `recent`, the newest eight incidents appear
first by default. Each pipe-separated entry has seven comma-separated
integers. They give Unix start time, confirmed offline milliseconds,
outcome, repeat flag, relay flag at onset, failed verdict count and elapsed
milliseconds from the first failure to first observed success or now
(−1 when unavailable). Path at onset does not establish cause.

Outcomes 1 through 7 mean open, interrupted, continuously observed recovery,
online after restart, legacy recovery, online after an observation gap
and open with a gap. Only outcome 3 contributes to `recoveries` and
`recoveredMs`. If evidence expires, a path disappears or checks become
inconclusive, the time of actual recovery remains unknown. For example,
one confirmed second offline and 59 seconds without evidence followed by
success give a 60-second observation interval and one second offline.

The private record is scoped to network, local admission, exit admission
and program version. The first read of the original v68 record preserves
counts and durations, marking old recoveries separately. A restart or
exit switch interrupts an open episode without counting it again.
Short-term observations reset between sessions. A failed save sets
`persisted` to false. An abrupt stop can lose time since the last checkpoint.

## Versions

- `api` changes only when existing clients would break. A client that finds a higher number should ask the user to update that client, and leave the service alone. A reply without `api` comes from Xtrim 62 or older and follows `api` 1, except that messages can precede the object.
- `version` is the version of the installed programs. It says nothing about compatibility.

## Install, update, remove

An app may bring the `xtrim` program and run `xtrim install` as root. It installs `/Library/Xtrim/xtrim` and the socket, and moves a running network to the new program. It refuses to replace a newer version. Offer an update only if your program is newer.

Do not remove `/Library/Xtrim`, the socket or the network when your app is removed: other apps may use them.

## Example

```python
import json, socket

def request(line, secret=""):
    s = socket.socket(socket.AF_UNIX)
    s.connect("/var/run/xtrim.sock")
    s.sendall(f"{line}\n{secret}\n".encode())
    reply = b"".join(iter(lambda: s.recv(65536), b"")).decode()
    text, _, code = reply.rstrip("\n").rpartition("exit ")
    return int(code or 1), text

code, text = request("state")
if code:
    raise RuntimeError("Xtrim state unavailable")
state = json.loads(text)
print("managed" if state.get("session_active") else "running" if state["running"] else "stopped", state["network"] and state["network"]["exit"])
```

`cli/control_test.py` runs this example against a real service.
