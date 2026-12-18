import Foundation

/// 配置种类：AXIS 与 WireGuard 的配置放在同一个配置目录、同一个列表里，按内容自动识别。
/// 规则与网络服务的 tunnel.DetectProfileKind（core/internal/tunnel/axis.go）相同，改一处要改两处：
/// 出现任一 AXIS 独有的写法即为 AXIS——密钥是 64 位十六进制；[Interface] 里有
/// Lanes / Workers / Duplicate / DataPath；一个 [Peer] 有多个 Endpoint。其余按 WireGuard。
enum ProfileKind: String {
    case wireguard, axis

    var exit: WgExit { self == .axis ? .axis : .wireguard }

    /// 当前选用的配置复制成哪个文件：WireGuard 是 default，AXIS 是 axis/default（互不影响）。
    var activeCopyName: String { self == .axis ? "axis/default" : "default" }

    static func detect(_ content: String) -> ProfileKind {
        var section = ""
        var peerEndpoints = 0
        for rawLine in content.split(whereSeparator: \.isNewline) {
            var line = Substring(rawLine)
            if let cut = line.firstIndex(where: { $0 == "#" || $0 == ";" }) { line = line[..<cut] }
            let trimmed = line.trimmingCharacters(in: .whitespaces)
            if trimmed.isEmpty { continue }
            if trimmed.hasPrefix("[") && trimmed.hasSuffix("]") {
                section = trimmed.dropFirst().dropLast().lowercased()
                peerEndpoints = 0
                continue
            }
            guard let eq = trimmed.firstIndex(of: "=") else { continue }
            let key = trimmed[..<eq].trimmingCharacters(in: .whitespaces).lowercased()
            let value = trimmed[trimmed.index(after: eq)...].trimmingCharacters(in: .whitespaces)
            switch key {
            case "pqidentity", "pqpeer": return .axis
            case "privatekey", "publickey", "presharedkey":
                if isHexKey(value) { return .axis }
            case "lanes", "workers", "duplicate", "datapath":
                if section == "interface" { return .axis }
            case "endpoint":
                if section == "peer" {
                    peerEndpoints += value.split(whereSeparator: { $0 == "," || $0 == " " || $0 == "\t" }).count
                    if peerEndpoints > 1 { return .axis }
                }
            default:
                break
            }
        }
        return .wireguard
    }

    // Structural guard for direct, offline saves. AXIS authenticates each signed pair.
    static func hasPairing(_ content: String) -> Bool {
        var identity = false
        var paired: [Bool] = []
        for raw in content.split(whereSeparator: \.isNewline) {
            let line = raw.prefix { $0 != "#" && $0 != ";" }.trimmingCharacters(in: .whitespaces)
            if line.lowercased() == "[peer]" { paired.append(false) }
            guard let eq = line.firstIndex(of: "=") else { continue }
            let key = line[..<eq].trimmingCharacters(in: .whitespaces).lowercased()
            let value = line[line.index(after: eq)...].trimmingCharacters(in: .whitespaces)
            switch key {
            case "privatekey": return false
            case "pqidentity":
                guard !identity, paired.isEmpty, value.utf8.count == 15040, value.allSatisfy(\.isHexDigit) else { return false }
                identity = true
            case "pqpeer":
                guard paired.last == false, value.utf8.count == 19560, value.allSatisfy(\.isHexDigit) else { return false }
                paired[paired.count - 1] = true
            default: break
            }
        }
        return identity && (1...16).contains(paired.count) && !paired.contains(false)
    }

    private static func isHexKey(_ value: String) -> Bool {
        value.count == 64 && value.allSatisfy { $0.isHexDigit }
    }
}
