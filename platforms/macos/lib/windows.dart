// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
import 'dart:async';
import 'dart:convert';
import 'dart:js_interop';

import 'package:flutter/services.dart';
import 'package:flutter_web_plugins/flutter_web_plugins.dart';

import 'main.dart' as desktop;

@JS('chrome.webview.postMessage')
external void _post(JSString message);
@JS('chrome.webview.addEventListener')
external void _listen(JSString event, JSFunction callback);
extension type _Message(JSObject _) implements JSObject {
  external JSString get data;
}

final _pending = <int, Completer<Object?>>{};
int _sequence = 0;

Future<Object?> _request(MethodCall call) {
  final id = ++_sequence;
  final done = _pending[id] = Completer<Object?>();
  _post(jsonEncode([id, call.method, call.arguments]).toJS);
  return done.future;
}

Future<void> main() async {
  final registrar = webPluginRegistrar;
  MethodChannel channel(String name) =>
      MethodChannel('xtrim/$name', const StandardMethodCodec(), registrar);
  _listen(
    'message'.toJS,
    ((_Message event) {
      final data = jsonDecode(event.data.toDart) as List;
      if (data.first == 'toggle') {
        channel('host').invokeMethod<void>('toggle').ignore();
      } else if (data.first == 'line') {
        channel(
          'lines/${data[1]}',
        ).invokeMethod<void>('line', data[2]).ignore();
      } else {
        _pending.remove(data.first)?.complete(data[1]);
      }
    }).toJS,
  );
  channel('host').setMethodCallHandler(_request);
  channel('look').setMethodCallHandler(_request);
  registrar.registerMessageHandler();
  await desktop.main();
}
