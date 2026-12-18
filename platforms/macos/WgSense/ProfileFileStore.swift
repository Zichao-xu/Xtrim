import Foundation

struct ProfileFileStore {
    let directory: URL

    init(homeDirectory: String = NSHomeDirectory()) {
        directory = URL(fileURLWithPath: homeDirectory)
            .appendingPathComponent(".local/share/wgsense/profiles")
    }

    func listProfiles() -> [String] {
        let files = (try? FileManager.default.contentsOfDirectory(
            at: directory,
            includingPropertiesForKeys: [.isRegularFileKey]
        )) ?? []
        return files
            .filter { $0.pathExtension == "conf" }
            .map { $0.deletingPathExtension().lastPathComponent }
            .sorted()
    }

    func readProfile(_ name: String) -> String? {
        try? String(contentsOf: profileURL(name), encoding: .utf8)
    }

    func saveProfile(_ name: String, content: String) throws {
        // AXIS 配置名带 axis/ 前缀，存在子目录里
        try FileManager.default.createDirectory(at: profileURL(name).deletingLastPathComponent(), withIntermediateDirectories: true)
        let target = profileURL(name)
        let temporary = target.deletingLastPathComponent().appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: temporary) }
        guard FileManager.default.createFile(atPath: temporary.path, contents: Data(content.utf8),
                                             attributes: [.posixPermissions: 0o600]) else {
            throw CocoaError(.fileWriteUnknown)
        }
        guard rename(temporary.path, target.path) == 0 else { throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO) }
    }

    func deleteProfile(_ name: String) throws {
        try FileManager.default.removeItem(at: profileURL(name))
    }

    func saveDefault(content: String) throws {
        try saveProfile("default", content: content)
    }

    private func profileURL(_ name: String) -> URL {
        directory.appendingPathComponent(name + ".conf")
    }
}
