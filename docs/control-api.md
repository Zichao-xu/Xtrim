# Control API of the macOS service

One background service per Mac owns the network: membership, connection, routes and the chosen exit. The `xtrim` command line, the Xtrim app and any other app control that same service. Closing or removing an app does not stop it.

This page is the contract for `api` 1. Linux, OpenWrt and Windows have the same service but no socket yet: use the [command line](../cli/README.md) there.

## Connect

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

Anything else fails with `unsupported request`. Text before the last line is for people: show it, do not parse it.

## State

```json
{"api": 1, "version": "62", "running": true,
 "network": {"format": 7, "network": "…", "admin": true, "exit": "",
             "members": [{"id": "…", "ip": "10.0.0.1", "ip6": "fd…", "name": "…", "self": true, "exit": false, "subnet": "-"}]},
 "tunnels": [{"addresses": ["10.0.0.1/32"], "peers": []}]}
```

- `network` is `null` before `create` or `join`. Its `exit` is the chosen member's address or id, empty for none.
- `running` says that the service is loaded. The Mac is connected when a tunnel also carries the own member's address. Other software may add tunnels.
- Fields can come in any order, and new ones can appear within the same `api`. Ignore what you do not know.

There are no notifications: read `state` every few seconds and after each request. Every client reads the same state, so all of them follow a change made in any of them. Requests that change something are not queued. If two clients choose an exit at the same time, the last choice written applies to all.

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
state = json.loads(text)
print("running" if state["running"] else "stopped", state["network"] and state["network"]["exit"])
```

`cli/control_test.py` runs this example against a real service.
