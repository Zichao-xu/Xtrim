# AXIS App

AXIS App is the client for AXIS private networks. Its goal is to make devices and services reachable under stable names and explicit access rules, across locations and operating systems.

## Product direction

Connect a phone to a home server, give a team access to internal services, or reach devices behind a gateway. A device keeps its network identity as it moves between networks. The client shows which devices and services you can reach, how a connection is routed, and what needs attention when it fails.

## Clients

Use the graphical client on a desktop or mobile device. Servers, routers, and embedded devices can join the same network through the node agent. Manage those devices from a CLI or another client.

## Architecture

Flutter and Dart provide a shared graphical interface and connection model. The app uses the same enrollment, peer configuration, and connection status interfaces across systems.

- [AXIS](..) provides the encrypted transport.
- [AXIS Platform](../platform/README.md#system-integrations) handles native tunnel integration and packaging by system.
- [AXIS Mesh](mesh.md) handles enrollment, peer configuration, and path selection.

## Open decision

Xtrim, the existing native macOS WireGuard client, is the product AXIS was started for. Decide whether AXIS App replaces Xtrim, or Xtrim becomes the macOS client of AXIS App's connection model, before building a second macOS interface. Until then, the Flutter choice covers the other platforms and is not final for macOS.

The app shows what the core and Mesh report. It does not add connection logic, retry policy, or path selection of its own.

## First milestone

Use the macOS client to reach a service on a Linux node, then change the client's network and verify that access recovers. Add a third device, revoke it, and verify that the original connection stays up. Repeat the access and recovery checks with a mobile client.
