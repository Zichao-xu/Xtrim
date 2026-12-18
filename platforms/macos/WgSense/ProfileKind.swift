import Foundation

enum ProfileKind {
    static let activeCopyName = "axis/default"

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

}
