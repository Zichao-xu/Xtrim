// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import Flutter
import WebKit

/// Only the two signed, self-contained drawings can be mounted. No network,
/// navigation, shared cookies, input, or script access to the host.
final class MotionFactory: NSObject, FlutterPlatformViewFactory {
  private let messenger: FlutterBinaryMessenger

  init(_ messenger: FlutterBinaryMessenger) {
    self.messenger = messenger
  }

  func createArgsCodec() -> FlutterMessageCodec & NSObjectProtocol {
    FlutterStandardMessageCodec.sharedInstance()
  }

  func create(withFrame frame: CGRect, viewIdentifier id: Int64, arguments: Any?) -> FlutterPlatformView {
    MotionView(frame, id, messenger, arguments as? String)
  }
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

private final class MotionView: NSObject, FlutterPlatformView, WKNavigationDelegate {
  private let web: WKWebView
  private let channel: FlutterMethodChannel
  private var pending: [String: Any]?
  private var updating = false
  private var ready = false
  private var failed = false

  init(_ frame: CGRect, _ id: Int64, _ messenger: FlutterBinaryMessenger, _ name: String?) {
    let config = WKWebViewConfiguration()
    config.websiteDataStore = .nonPersistent()
    config.defaultWebpagePreferences.preferredContentMode = .mobile
    web = WKWebView(frame: frame, configuration: config)
    channel = FlutterMethodChannel(name: "xtrim/background/\(id)", binaryMessenger: messenger)
    super.init()
    let scripts = web.configuration.userContentController
    scripts.add(Reflection(channel), name: "light")
    scripts.addUserScript(WKUserScript(
      source: "window.reflect = v => webkit.messageHandlers.light.postMessage(v)",
      injectionTime: .atDocumentStart, forMainFrameOnly: true))
    web.isOpaque = false
    web.backgroundColor = .clear
    web.scrollView.backgroundColor = .clear
    web.scrollView.contentInsetAdjustmentBehavior = .never
    web.scrollView.isScrollEnabled = false
    web.scrollView.scrollsToTop = false
    web.isUserInteractionEnabled = false
    web.accessibilityElementsHidden = true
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
    guard let name = name, ["accord", "register"].contains(name),
          let file = Bundle.main.url(forResource: FlutterDartProject.lookupKey(
            forAsset: "assets/motion/\(name).html"), withExtension: nil),
          let html = try? String(contentsOf: file, encoding: .utf8) else {
      failed = true
      return
    }
    web.loadHTMLString(html, baseURL: nil)
  }

  func view() -> UIView { web }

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
