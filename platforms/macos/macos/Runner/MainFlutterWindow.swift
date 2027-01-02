// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import Cocoa
import FlutterMacOS

class MainFlutterWindow: NSWindow {
  override func awakeFromNib() {
    let controller = FlutterViewController()
    contentViewController = controller
    setContentSize(NSSize(width: 920, height: 600))
    contentMinSize = NSSize(width: 780, height: 500)
    styleMask.insert(.fullSizeContentView)
    titlebarAppearsTransparent = true
    titleVisibility = .hidden
    center()
    isReleasedWhenClosed = false  // closing hides it; the menu bar opens it again
    RegisterGeneratedPlugins(registry: controller)
    controller.registrar(forPlugin: "XtrimMotion").register(
      MotionFactory(controller.engine.binaryMessenger), withId: "xtrim/background")
    (NSApp.delegate as? AppDelegate)?.attach(controller.engine.binaryMessenger)
    super.awakeFromNib()
  }
}
