# AXIS Windows client privacy notice

WinGet extracts the portable files and registers the command. It does not
start a tunnel, run the bundled PowerShell scripts or install the driver.

## What the client stores and shares

AXIS keeps configuration, keys and network membership on your device.
Protect this directory, backups and invitations. Invitations can contain
connection addresses and grant access to a network. Network members receive
roster information such as device names, public identities, tunnel addresses
and route assignments. Peers can learn each other's network addresses.
Local discovery broadcasts can be observed on the local network.

Tunnel traffic is encrypted between AXIS endpoints. Network observers and
relays can still see addresses, packet sizes and timing. If you select an
exit or gateway, that device forwards traffic outside the tunnel and can
see destinations and any content without separate application encryption.

## Public discovery and your choices

Mesh uses public discovery by default. DNS resolvers can see host lookups.
STUN services see your source address and port. MQTT brokers can see your
address, timing, topic identifiers and encrypted address messages. Operators
control their own logs and retention. See the [service list and configuration](mesh/native/MANAGED.md#internet-discovery).

With the Mesh service stopped, run `xtrim mesh internet off` in the relevant
home to disable public presets. Explicit AXIS_INVITE_STUN and AXIS_HINT_MQTT
settings override the presets. Clear any custom settings as well. This may
limit cross-network connections. Local discovery and peer traffic continue
when you restart Mesh.

Stop the service before removing local state. Removing the portable package
alone may leave configuration and keys on disk. Local deletion cannot remove
copies held by other members or service operators.

For questions, use [AXIS issues](https://github.com/Zichao-xu/AXIS/issues).
Issues are public. Never post keys, invitations, addresses or raw logs.
