// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import Flutter
import UIKit
import GameController

@main
@objc class AppDelegate: FlutterAppDelegate, FlutterImplicitEngineDelegate {
  override func application(
    _ application: UIApplication,
    didFinishLaunchingWithOptions launchOptions: [UIApplication.LaunchOptionsKey: Any]?
  ) -> Bool {
    return super.application(application, didFinishLaunchingWithOptions: launchOptions)
  }

  func didInitializeImplicitFlutterEngine(_ engineBridge: FlutterImplicitEngineBridge) {
    GeneratedPluginRegistrant.register(with: engineBridge.pluginRegistry)
    let input = FlutterBasicMessageChannel(name: "xtrim/controller",
      binaryMessenger: engineBridge.applicationRegistrar.messenger(), codec: FlutterStringCodec.sharedInstance())
    NotificationCenter.default.addObserver(forName: .GCControllerDidConnect, object: nil,
                                           queue: .main) { event in
      if let controller = event.object as? GCController { Self.bind(controller, to: input) }
    }
    for controller in GCController.controllers() { Self.bind(controller, to: input) }
    let registrar = engineBridge.applicationRegistrar
    registrar.register(MotionFactory(registrar.messenger()), withId: "xtrim/background")
    AxisRegister(engineBridge.pluginRegistry.registrar(forPlugin: "AxisBridge")!)
  }

  private static func bind(_ controller: GCController, to input: FlutterBasicMessageChannel) {
    func button(_ button: GCControllerButtonInput, _ command: String) {
      button.pressedChangedHandler = { _, _, pressed in
        guard pressed, UIApplication.shared.applicationState == .active else { return }
        input.sendMessage(command)
      }
    }
    func directions(_ pad: GCControllerDirectionPad) {
      button(pad.up, "up")
      button(pad.down, "down")
      button(pad.left, "left")
      button(pad.right, "right")
    }
    if let pad = controller.extendedGamepad {
      directions(pad.dpad)
      directions(pad.leftThumbstick)
      button(pad.buttonA, "select")
      button(pad.buttonB, "back")
    } else if let pad = controller.microGamepad {
      directions(pad.dpad)
      button(pad.buttonA, "select")
      button(pad.buttonX, "back")
    }
  }
}
