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
            .filter { readProfile($0) != nil }
            .sorted()
    }

    private func allowed(_ name: String) -> Bool {
        name == ProfileKind.activeCopyName || (!name.isEmpty && name != "default" && !name.contains("/") && !name.contains("\0"))
    }

    func canWrite(_ name: String) -> Bool {
        guard allowed(name) else { return false }
        let path = profileURL(name).path
        return !FileManager.default.fileExists(atPath: path) || readProfile(name) != nil
    }

    func readProfile(_ name: String) -> String? {
        guard allowed(name), let text = try? String(contentsOf: profileURL(name), encoding: .utf8),
              ProfileKind.hasPairing(text) else { return nil }
        return text
    }

    func saveProfile(_ name: String, content: String) throws {
        guard canWrite(name), ProfileKind.hasPairing(content) else { throw CocoaError(.fileWriteNoPermission) }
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
        guard readProfile(name) != nil else { throw CocoaError(.fileWriteNoPermission) }
        try FileManager.default.removeItem(at: profileURL(name))
    }

    private func profileURL(_ name: String) -> URL {
        directory.appendingPathComponent(name + ".conf")
    }
}
