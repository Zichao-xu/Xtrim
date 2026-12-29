# Xtrim

Xtrim is the client for AXIS private networks. Its goal is to make devices and services reachable under stable names and explicit access rules, across locations and operating systems.

## Product direction

Connect a phone to a home server, give a team access to internal services, or reach devices behind a gateway. A device keeps its network identity as it moves between networks. The client shows which devices and services you can reach, how a connection is routed, and what needs attention when it fails.

## Clients

Use the graphical client on a desktop or mobile device. Servers, routers, and embedded devices can join the same network through the node agent. Manage those devices from a CLI or another client.

## Architecture

Flutter provides shared presentation. The Mac app uses the [control service](control-api.md). Mobile apps use the VPN host on each platform.

- [AXIS](..) provides the encrypted transport.
- [AXIS Platform](https://github.com/Zichao-xu/AXIS/blob/main/platform/README.md#system-integrations) handles native tunnel integration and packaging by system.
- [AXIS Mesh](mesh.md) handles enrollment, peer configuration, and path selection.

## iPhone integration

[Xtrim for iPhone](https://github.com/Zichao-xu/Xtrim/tree/main/platforms/ios) connects the Flutter dashboard to a packet tunnel extension. The app lives in the Xtrim repository. The provider, status transport and packet adapter live in [`mesh/ios`](../mesh/ios). The extension runs native Mesh and AXIS for one managed format 7 network. By default only signed IPv4 member addresses enter the tunnel. A user can opt into an administrator-authorized [IPv4 exit](../mesh/native/MANAGED.md#exit-and-subnet-authorization).

## macOS integration

The [Mac app](../platforms/macos/) bundles the Xtrim programs. It shares a [Flutter UI package](../platforms/ui/) with the mobile app. Each client supplies its own host integration. The native Mac app is a separate closed-source product. Download it from [Xtrim Pro](https://github.com/Zichao-xu/Xtrim-Pro).

The app shows what the core and Mesh report. It does not add connection logic, retry policy, or path selection of its own.

## First milestone

Use the macOS client to reach a service on a Linux node, then change the client's network and verify that access recovers. Add a third device, revoke it, and verify that the original connection stays up. Repeat the access and recovery checks with a mobile client.
