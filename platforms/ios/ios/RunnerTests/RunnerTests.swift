// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import XCTest

final class RunnerTests: XCTestCase {
  func testPacketTunnel() throws {
    let dir = try XCTUnwrap(Bundle.main.builtInPlugInsURL)
    let tunnel = try XCTUnwrap(Bundle(url: dir.appendingPathComponent("AxisTunnel.appex")))
    let name = try XCTUnwrap(tunnel.infoDictionary?["CFBundleName"] as? String)
    XCTAssertFalse(name.isEmpty)
    let parent = try XCTUnwrap(Bundle.main.bundleIdentifier)
    XCTAssertTrue(tunnel.bundleIdentifier?.hasPrefix(parent + ".") == true)
    let info = try XCTUnwrap(tunnel.infoDictionary?["NSExtension"] as? [String: Any])
    XCTAssertEqual(info["NSExtensionPrincipalClass"] as? String, "AxisTunnel")
    XCTAssertEqual(info["NSExtensionPointIdentifier"] as? String, "com.apple.networkextension.packet-tunnel")
  }
}
