// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

#if os(macOS)
import FlutterMacOS
import Cocoa
#else
import Flutter
#endif
import WebKit

/// Only the two signed, self-contained drawings can be mounted. No network,
/// navigation, shared cookies, input, or script access to the host.
final class MotionFactory: NSObject, FlutterPlatformViewFactory {
  private let messenger: FlutterBinaryMessenger

  init(_ messenger: FlutterBinaryMessenger) {
    self.messenger = messenger
  }

  #if os(macOS)
  func createArgsCodec() -> (FlutterMessageCodec & NSObjectProtocol)? {
    FlutterStandardMessageCodec.sharedInstance()
  }
  #else
  func createArgsCodec() -> FlutterMessageCodec & NSObjectProtocol {
    FlutterStandardMessageCodec.sharedInstance()
  }
  #endif

  #if os(macOS)
  func create(withViewIdentifier id: Int64, arguments: Any?) -> NSView {
    MotionView(.zero, id, messenger, arguments as? String)
  }
  #else
  func create(withFrame frame: CGRect, viewIdentifier id: Int64, arguments: Any?) -> FlutterPlatformView {
    MotionView(frame, id, messenger, arguments as? String)
  }
  #endif
}

// The renderer can publish only a numeric sample of its current drawing.
// This object holds no web view or reference to application services.
private final class Reflection: NSObject, WKScriptMessageHandler {
  let channel: FlutterMethodChannel

  init(_ channel: FlutterMethodChannel) { self.channel = channel }

  func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage) {
    guard message.frameInfo.isMainFrame, let values = message.body as? [NSNumber],
          values.count == 4 || values.count == 23 else { return }
    channel.invokeMethod("light", arguments: values)
  }
}

#if os(macOS)
private typealias MotionBase = NSView
#else
private typealias MotionBase = NSObject
extension MotionView: FlutterPlatformView {
  func view() -> UIView { web }
}
#endif

private final class MotionView: MotionBase, WKNavigationDelegate {
  private let web: WKWebView
  private let channel: FlutterMethodChannel
  private var pending: [String: Any]?
  private var updating = false
  private var ready = false
  private var failed = false

  init(_ frame: CGRect, _ id: Int64, _ messenger: FlutterBinaryMessenger, _ name: String?) {
    let config = WKWebViewConfiguration()
    config.websiteDataStore = .nonPersistent()
    #if os(iOS)
    config.defaultWebpagePreferences.preferredContentMode = .mobile
    #endif
    web = WKWebView(frame: frame, configuration: config)
    channel = FlutterMethodChannel(name: "xtrim/background/\(id)", binaryMessenger: messenger)
    #if os(macOS)
    super.init(frame: frame)
    web.autoresizingMask = [.width, .height]
    web.setAccessibilityElement(false)
    addSubview(web)
    #else
    super.init()
    #endif
    let scripts = web.configuration.userContentController
    scripts.add(Reflection(channel), name: "light")
    scripts.addUserScript(WKUserScript(
      source: "window.reflect = v => webkit.messageHandlers.light.postMessage(v)",
      injectionTime: .atDocumentStart, forMainFrameOnly: true))
    #if os(iOS)
    web.isOpaque = false
    web.backgroundColor = .clear
    web.scrollView.backgroundColor = .clear
    web.scrollView.contentInsetAdjustmentBehavior = .never
    web.scrollView.isScrollEnabled = false
    web.scrollView.scrollsToTop = false
    web.isUserInteractionEnabled = false
    web.accessibilityElementsHidden = true
    #endif
    web.navigationDelegate = self
    channel.setMethodCallHandler { [weak self] call, result in
      guard let self = self else { return result(nil) }
      switch call.method {
      case "update":
        self.pending = call.arguments as? [String: Any]
        self.flush()
        result(nil)
      default:
        result(FlutterMethodNotImplemented)
      }
    }
    #if os(macOS)
    let assets = Bundle.main.privateFrameworksURL?.appendingPathComponent("App.framework/Resources/flutter_assets/assets/motion")
    #else
    let assets = Bundle.main.resourceURL?.appendingPathComponent(FlutterDartProject.lookupKey(forAsset: "assets/motion"))
    #endif
    guard let name = name, ["accord", "register"].contains(name),
          let file = assets?.appendingPathComponent("\(name).html"),
          let html = try? String(contentsOf: file, encoding: .utf8) else {
      failed = true
      return
    }
    web.loadHTMLString(html, baseURL: nil)
  }

  #if os(macOS)
  required init?(coder: NSCoder) { fatalError("Programmatic background only") }
  override func hitTest(_ point: NSPoint) -> NSView? { nil }
  #endif

  private func flush() {
    guard let state = pending else { return }
    if failed {
      channel.invokeMethod("failed", arguments: nil)
      return
    }
    // One in flight. Scrolling can replace the pending geometry many times.
    guard ready, !updating else { return }
    updating = true
    pending = nil
    web.callAsyncJavaScript("return window.xtrim(state)", arguments: ["state": state],
                            in: nil, in: .page) { [weak self] result in
      guard let self = self else { return }
      self.updating = false
      if case .success(let ok) = result, ok as? Bool == true {
        self.flush()
      } else {
        self.fail()
      }
    }
  }

  private func fail() {
    failed = true
    channel.invokeMethod("failed", arguments: nil)
  }

  func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction,
               decisionHandler: @escaping (WKNavigationActionPolicy) -> Void) {
    decisionHandler(!ready && action.request.url?.absoluteString == "about:blank" ? .allow : .cancel)
  }

  func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) {
    ready = true
    flush()
  }

  func webView(_ webView: WKWebView, didFail navigation: WKNavigation!, withError error: Error) { fail() }
  func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!,
               withError error: Error) { fail() }
  func webViewWebContentProcessDidTerminate(_ webView: WKWebView) { fail() }

  deinit {
    channel.setMethodCallHandler(nil)
    web.stopLoading()
  }
}
