import Foundation

struct DaemonStatus: Codable, Equatable {
    var trusted_network: Bool?
    var at_home: Bool
    var state: String
    var paused: Bool
    var desired_vpn_enabled: Bool?
    var desired_guard_enabled: Bool?
    var service: String
    var passive: Bool?
    var auto_connect_untrusted: Bool?
    var auto_connect_away: Bool?
    var app_owned: Bool?
    var health_failures: Int?
    var auto_failures: Int?
    var next_auto_attempt: String?
    var last_health_check: String?
    var last_auto_up: String?
    var tunnel_interface: String?
    var last_handshake: String?
    var last_handshake_age_seconds: Int?
    var peer_tx_bytes: UInt64?
    var peer_rx_bytes: UInt64?
    /// 发包地址失效后自愈重绑（BindUpdate）的累计次数。
    var bind_rebinds: Int?
    /// 在跑的数据面：wireguard / axis。AXIS 另报协议版本与每条路径。
    var tunnel_backend: String?
    var axis_protocol_version: Int?
    var axis_paths: [AXISPath]?
    var network_interfaces: [NetworkInterface]?
    var firewall: FirewallStatus?
    /// 隧道接管了什么、哪些不走隧道以及原因。
    var coverage: TunnelCoverage?
    /// 当前出口：wireguard / axis / mihomo。旧版网络服务没有这个字段 = 只有 WireGuard。
    var exit: String?
    /// 当前网关与信任判定（受信任 = 网关 MAC 在受信任列表里）。旧版网络服务没有这个字段。
    var gateway: GatewayVerdict?

    var isTrustedNetwork: Bool { trusted_network ?? at_home }

    var primaryIPv4: String? {
        network_interfaces?.lazy.compactMap { $0.ipv4s.first }.first
    }
}

/// 出站拦截当前实际生效情况（daemon 侧 pf + hosts）。
struct FirewallStatus: Codable, Equatable {
    var active: Bool
    var forced: Bool
    var reason: String
    var interfaces: [String]?
    /// 隧道锁定生效中：全局隧道连着，物理网卡只放行局域网与 WG 服务器。
    var locked: Bool?
    /// 锁定的出口（旧版网络服务）。
    var lock_kind: String?
    /// 出口在线，纯良休眠（新版网络服务）。
    var dormant: Bool?
    /// 当前出口与健康判断（新版网络服务）。
    var exit: String?
    var exit_online: Bool?
    var exit_detail: String?
    /// 本套规则生效以来被拒绝的出站包数。
    var blocked_packets: UInt64?
    /// 放行项当前解析到的地址，普通拦截模式下才有。
    var allowed_hosts: [FirewallAllowedHost]?
    var error: String?
    var updated_at: String?
}

/// 一个放行项及其解析结果。
struct FirewallAllowedHost: Codable, Equatable {
    var host: String
    var ips: [String]?
}

/// 出站拦截设置，单独存于 daemon 的 firewall.json，不随 /api/config 同步。
struct FirewallSettings: Codable, Equatable {
    /// 拦截物理网卡上的境外直连（字段名沿用 v1.0.4）。
    var auto_block: Bool
    var force_domestic: Bool
    /// 关闭隧道锁定（默认 nil/false = 锁定）。
    var allow_bypass: Bool?
    /// 连诊断探测（ICMP 回显，traceroute / ping）也拦（默认 nil/false = 普通拦截模式下放行探测）。
    var block_probes: Bool?
    /// 拦截境外直连时额外放行的域名或 IP。nil = 运行中的服务还不支持。
    var allow_hosts: [String]?
}

/// 隧道覆盖范围（daemon /api/status 的 coverage）。
struct TunnelCoverage: Codable, Equatable {
    var full_tunnel: Bool
    var ipv6: TunnelIPv6Status
    var bypass: [TunnelBypassPath]?
    var dns: [String]?
    var dns_service: String?
}

struct TunnelIPv6Status: Codable, Equatable {
    var mode: String
    var state: String
    var address: String?
    var derived: Bool?
    var last_probe: String?
    var last_probe_ok: Bool?
    var next_probe: String?
    var targets: [String]?
    var error: String?
}

struct TunnelBypassPath: Codable, Equatable, Hashable {
    var destination: String
    var via: String
    var reason: String
}

/// 全局隧道的公网 IPv6 设置（daemon /api/tunnel/ipv6）。
struct TunnelIPv6Settings: Codable, Equatable {
    var mode: String
    var prefix: String
    var probe_targets: [String]
}

/// 内置代理内核（daemon /api/mihomo）。
struct MihomoStatus: Codable, Equatable {
    /// 这份网络服务带了内核。
    var bundled: Bool
    var version: String?
    /// 用户希望它运行（跨服务重启保持）。
    var desired: Bool
    var running: Bool
    var pid: Int?
    var started_at: String?
    var controller: String
    var mixed_port: Int
    var config_path: String
    var user: String?
    /// 上次意外退出的原因。
    var last_exit: String?
    var error: String?
    /// 配置来源（从 op 同步时为 root@host:/etc/mihomo）；nil = 默认配置，不能作为出口。
    var source: String?
    var synced_at: String?
    /// 同步时剔除的、只能在路由器上用的节点。
    var dropped: [String]?
    /// GEO 数据库齐全（旧版网络服务不报 = 当作不齐）。
    var geo_ready: Bool?
    /// 正在被接管 DNS 的网络服务（如 Wi-Fi）。
    var dns_service: String?
}

struct FirewallResponse: Codable, Equatable {
    var settings: FirewallSettings
    var status: FirewallStatus
}

struct NetworkInterface: Codable, Equatable {
    var name: String
    var hardware_port: String?
    var ipv4s: [String]
    var active: Bool
    var priority: Int?
    var speed_mbps: Int?
}

struct TrafficStats: Codable, Equatable {
    var tx_speed: Double
    var rx_speed: Double
    var tx_bytes: UInt64
    var rx_bytes: UInt64
}

struct DaemonLogsResponse: Codable {
    let lines: [String]
    let count: Int
}

struct ProfileExportResponse: Codable {
    let name: String
    let content: String
}

struct WGProfile: Codable {
    var name: String = ""
    var privateKey: String = ""
    var address: String = ""
    var dns: String = ""
    var mtu: Int = 1420
    var publicKey: String = ""
    var presharedKey: String = ""
    var endpoint: String = ""
    var allowedIPs: String = "0.0.0.0/0, ::/0"
    var keepalive: Int = 25

    var wireGuardConfig: String {
        """
        [Interface]
        PrivateKey = \(privateKey)
        Address = \(address)
        DNS = \(dns)
        MTU = \(mtu)

        [Peer]
        PublicKey = \(publicKey)
        PresharedKey = \(presharedKey)
        Endpoint = \(endpoint)
        AllowedIPs = \(allowedIPs)
        PersistentKeepalive = \(keepalive)
        """
    }
}

// MARK: - 受信任网关

/// 当前物理网卡的默认网关。mac 为空表示读不到（按未受信任处理）。
struct GatewayCurrent: Codable, Equatable {
    var interface: String
    var hardware_port: String?
    var ip: String
    var mac: String?
}

struct GatewayVerdict: Codable, Equatable {
    var current: GatewayCurrent?
    var trusted: Bool
    /// 命中的受信任网关名。
    var name: String?
    /// 从按网段信任的旧版升级上来、还没确认任何网关，而当前 IP 在旧网段里。
    var legacy_match: Bool?
}

struct TrustedGateway: Codable, Equatable, Identifiable {
    var mac: String
    var name: String
    var added_at: String
    var last_seen: String?
    var id: String { mac }
}

struct SeenGateway: Codable, Equatable, Identifiable {
    var mac: String
    var ip: String
    var interface: String
    var hardware_port: String?
    var first_seen: String
    var last_seen: String
    var id: String { mac }
}

struct GatewayDecision: Codable, Equatable, Identifiable {
    var at: String
    var ip: String?
    var mac: String?
    var interface: String?
    var name: String?
    var trusted: Bool
    var id: String { at + (mac ?? "") }
}

/// /api/gateway 的完整内容。
struct GatewayState: Codable, Equatable {
    var current: GatewayCurrent?
    var trusted: Bool
    var name: String?
    var legacy_match: Bool?
    var trusted_list: [TrustedGateway]
    var seen: [SeenGateway]
    var decisions: [GatewayDecision]
}

enum WgGatewayTime {
    private static let fractional: ISO8601DateFormatter = {
        let f = ISO8601DateFormatter()
        f.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return f
    }()
    private static let plain = ISO8601DateFormatter()

    static func date(_ text: String?) -> Date? {
        guard let text, !text.isEmpty else { return nil }
        return fractional.date(from: text) ?? plain.date(from: text)
    }
}

/// AXIS 的一条路径（AXIS 一个对端可以有多条路径，自己在路径间切换）。
struct AXISPath: Codable, Equatable, Hashable {
    var endpoint: String
    var state: String
    var rtt_usec: UInt64?
}

/// AXIS 出口状态（/api/axis）：是否内置 axis-tun、有哪些 AXIS 配置、选用的是哪份。
struct AXISEngineUpdate: Codable, Equatable {
    var current: String
    var latest: String?
    var pending: String?
    var state: String
}

struct AXISMember: Codable, Equatable, Identifiable {
    let id: String
    let ip: String
    let name: String
    let isLocal: Bool
    let exit: Bool
    var route: String?
    var paths: [AXISPath]?
    var handshake: Int?
    var rx: UInt64?
    var tx: UInt64?
    enum CodingKeys: String, CodingKey {
        case id, ip, name, exit, route, paths, handshake, rx, tx
        case isLocal = "self"
    }
    var title: String {
        if isLocal { return String(localized: "本机", bundle: .wgLocalized) }
        if !name.isEmpty { return name }
        return exit ? String(localized: "出口节点", bundle: .wgLocalized) : ip
    }
    func matches(_ query: String) -> Bool {
        query.isEmpty || [name, title, ip].contains { $0.localizedCaseInsensitiveContains(query) }
    }
}

struct AXISRoster: Codable, Equatable {
    var local: String
    var peer: String
    var version: String
    var members: [AXISMember]?
    var effective: String?

    var devices: [AXISMember] {
        if let members { return members }
        // Compatibility with a running v52 daemon until its upgrade.
        return [AXISMember(id: local, ip: local, name: "", isLocal: true, exit: false),
                AXISMember(id: peer, ip: peer, name: "", isLocal: false, exit: true, route: "exit")]
    }
    var exits: [AXISMember] {
        devices.filter { !$0.isLocal && $0.exit && $0.route != nil }.sorted { $0.title.localizedStandardCompare($1.title) == .orderedAscending }
    }
}

struct AXISStatus: Codable, Equatable {
    var mesh: AXISRoster?
    var route: String?
    var profile_ready: Bool?
    var usingMesh: Bool { route == "home" || usesExit }
    var usesExit: Bool { route == "exit" || route?.hasPrefix("exit:") == true }
    var chosen: AXISMember? { mesh?.exits.first { $0.route == route } }
    var update: AXISEngineUpdate?
    var needs_pairing: Bool?
    var bundled: Bool
    var version: String?
    var profiles: [String]
    var active: String?
    var configured: Bool
    /// 数据面：kernel（内核扩展）/ userspace（用户态后备）；旧服务没有这些字段。
    var data_path: String?
    var kernel_available: Bool?
    var kernel_note: String?
}
