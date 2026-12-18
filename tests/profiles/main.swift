import Foundation

// Run against a temporary home, including the offline fallback used during daemon upgrades.
let home = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
defer { try? FileManager.default.removeItem(at: home) }
let store = ProfileFileStore(homeDirectory: home.path)
try FileManager.default.createDirectory(at: store.directory, withIntermediateDirectories: true)
let legacy = "[Interface]\nPrivateKey = old\n"
let axis = "[Interface]\nPQIdentity = " + String(repeating: "a", count: 15040)
    + "\nAddress = 192.0.2.1/32\n[Peer]\nPQPeer = " + String(repeating: "b", count: 19560)
    + "\nPublicKey = " + String(repeating: "c", count: 64)
for name in ["default", "saved"] {
    let file = store.directory.appendingPathComponent(name + ".conf")
    try legacy.write(to: file, atomically: true, encoding: .utf8)
    precondition(store.readProfile(name) == nil && !store.canWrite(name))
    precondition((try? store.saveProfile(name, content: axis)) == nil)
    precondition((try? store.deleteProfile(name)) == nil)
    let preserved = try String(contentsOf: file, encoding: .utf8)
    precondition(preserved == legacy)
}
for name in ["pair", ProfileKind.activeCopyName] {
    try store.saveProfile(name, content: axis)
    precondition((try? store.saveProfile(name, content: legacy)) == nil)
    precondition(store.readProfile(name) == axis)
}
precondition(store.listProfiles() == ["pair"])
try store.deleteProfile("pair")
precondition(store.listProfiles().isEmpty)
