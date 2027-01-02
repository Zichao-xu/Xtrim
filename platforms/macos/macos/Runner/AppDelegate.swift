// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import Cocoa
import FlutterMacOS
import Security
import UserNotifications

// What Flutter cannot do itself: the menu bar item, the keychain and the names given to devices.
@main
class AppDelegate: FlutterAppDelegate, UNUserNotificationCenterDelegate {
  private var item: NSStatusItem?
  private var channel: FlutterMethodChannel?
  private let exitNotice = "xtrim.exit"
  private var pendingAlert: UNMutableNotificationContent?
  private var askedForAlerts = false

  override func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { false }
  override func applicationSupportsSecureRestorableState(_ app: NSApplication) -> Bool { true }
  override func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows: Bool) -> Bool {
    openWindow()
    return true
  }

  func attach(_ messenger: FlutterBinaryMessenger) {
    signal(SIGPIPE, SIG_IGN)  // a program that hangs up is an error to report, not a reason to die
    UNUserNotificationCenter.current().delegate = self
    clearExitAlert()
    FlutterMethodChannel(name: "xtrim/look", binaryMessenger: messenger).setMethodCallHandler { call, reply in
      if call.method == "background" {
        if let name = call.arguments as? String { UserDefaults.standard.set(name, forKey: "background") }
        reply(UserDefaults.standard.string(forKey: "background"))
        return
      }
      if let plain = call.arguments as? Bool { UserDefaults.standard.set(plain, forKey: "plainLook") }
      reply(UserDefaults.standard.bool(forKey: "plainLook"))
    }
    let channel = FlutterMethodChannel(name: "xtrim/host", binaryMessenger: messenger)
    channel.setMethodCallHandler { [weak self] call, reply in
      let args = call.arguments as? [String: Any] ?? [:]
      let key = args["key"] as? String ?? ""
      switch call.method {
      case "secret": reply(Secret.read(key))
      case "keep": reply(Secret.write(key, args["value"] as? String ?? ""))
      case "names": reply(UserDefaults.standard.dictionary(forKey: "names") ?? [:])
      case "rename":
        var names = UserDefaults.standard.dictionary(forKey: "names") ?? [:]
        names[key] = args["value"] as? String
        UserDefaults.standard.set(names, forKey: "names")
        reply(nil)
      case "computer": reply(Host.current().localizedName)
      case "programs": reply(Bundle.main.resourceURL?.appendingPathComponent("bin").path)
      case "exitAlert":
        if let title = args["title"] as? String, let body = args["body"] as? String {
          self?.notifyExit(title, body)
        }
        reply(nil)
      case "clearExitAlert":
        self?.clearExitAlert()
        reply(nil)
      case "menu":
        self?.menu(args)
        reply(nil)
      default: reply(FlutterMethodNotImplemented)
      }
    }
    self.channel = channel
  }

  private func clearExitAlert() {
    pendingAlert = nil
    let center = UNUserNotificationCenter.current()
    center.removePendingNotificationRequests(withIdentifiers: [exitNotice])
    center.removeDeliveredNotifications(withIdentifiers: [exitNotice])
  }

  private func notifyExit(_ title: String, _ body: String) {
    let content = UNMutableNotificationContent()
    content.title = title
    content.body = body
    pendingAlert = content
    let center = UNUserNotificationCenter.current()
    center.getNotificationSettings { [weak self] settings in
      DispatchQueue.main.async {
        guard let self, self.pendingAlert === content else { return }
        switch settings.authorizationStatus {
        case .authorized, .provisional:
          self.postExitAlert()
        case .notDetermined where !self.askedForAlerts:
          self.askedForAlerts = true
          center.requestAuthorization(options: [.alert]) { [weak self] granted, _ in
            if granted { DispatchQueue.main.async { self?.postExitAlert() } }
          }
        default: break
        }
      }
    }
  }

  private func postExitAlert() {
    // Permission may arrive after recovery or a change of exit.
    guard let content = pendingAlert else { return }
    let request = UNNotificationRequest(identifier: exitNotice, content: content, trigger: nil)
    UNUserNotificationCenter.current().add(request) { _ in
      DispatchQueue.main.async {
        if self.pendingAlert == nil { self.clearExitAlert() }
      }
    }
  }

  func userNotificationCenter(_ center: UNUserNotificationCenter, didReceive response: UNNotificationResponse,
                              withCompletionHandler completionHandler: @escaping () -> Void) {
    DispatchQueue.main.async {
      if response.actionIdentifier == UNNotificationDefaultActionIdentifier { self.openWindow() }
      completionHandler()
    }
  }

  private func menu(_ state: [String: Any]) {
    let item = self.item ?? NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
    self.item = item
    let on = state["on"] as? Bool ?? false
    let title = state["title"] as? String ?? "Xtrim"
    item.button?.image = NSImage(
      systemSymbolName: on ? "point.3.filled.connected.trianglepath.dotted" : "point.3.connected.trianglepath.dotted",
      accessibilityDescription: title)
    item.button?.appearsDisabled = !on
    let menu = NSMenu()
    menu.addItem(withTitle: title, action: nil, keyEquivalent: "")
    if let toggle = state["toggle"] as? String { add(toggle, #selector(toggleConnection), to: menu) }
    let devices = state["devices"] as? [[String: String]] ?? []
    if !devices.isEmpty {
      menu.addItem(.separator())
      menu.addItem(withTitle: state["copy"] as? String ?? "", action: nil, keyEquivalent: "")
    }
    for device in devices {
      let entry = add("\(device["name"] ?? "")  \(device["ip"] ?? "")", #selector(copyAddress(_:)), to: menu)
      entry.representedObject = device["ip"]
    }
    menu.addItem(.separator())
    add(state["open"] as? String ?? "", #selector(openWindow), to: menu)
    let quit = menu.addItem(withTitle: state["quit"] as? String ?? "", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
    quit.target = NSApp
    item.menu = menu
  }

  @discardableResult
  private func add(_ title: String, _ action: Selector, to menu: NSMenu) -> NSMenuItem {
    let entry = menu.addItem(withTitle: title, action: action, keyEquivalent: "")
    entry.target = self
    return entry
  }

  @objc private func toggleConnection() { channel?.invokeMethod("toggle", arguments: nil) }
  @objc private func copyAddress(_ sender: NSMenuItem) {
    NSPasteboard.general.clearContents()
    NSPasteboard.general.setString(sender.representedObject as? String ?? "", forType: .string)
  }
  @objc private func openWindow() {
    NSApp.activate(ignoringOtherApps: true)
    mainFlutterWindow?.makeKeyAndOrderFront(nil)
  }
}

// The administrator passphrase of a network, in the login keychain.
private enum Secret {
  private static func query(_ key: String) -> [CFString: Any] {
    [kSecClass: kSecClassGenericPassword, kSecAttrService: "Xtrim", kSecAttrAccount: key]
  }
  static func read(_ key: String) -> String? {
    var found: CFTypeRef?
    let query = query(key).merging([kSecReturnData: true]) { $1 }
    guard SecItemCopyMatching(query as CFDictionary, &found) == errSecSuccess, let data = found as? Data else { return nil }
    return String(data: data, encoding: .utf8)
  }
  static func write(_ key: String, _ value: String) -> Bool {
    let data = [kSecValueData: Data(value.utf8)]
    if SecItemUpdate(query(key) as CFDictionary, data as CFDictionary) == errSecSuccess { return true }
    return SecItemAdd(query(key).merging(data) { $1 } as CFDictionary, nil) == errSecSuccess
  }
}
