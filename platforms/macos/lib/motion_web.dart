// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
import 'dart:convert';
import 'dart:js_interop';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_web_plugins/flutter_web_plugins.dart';
import 'package:xtrim_ui/drawing.dart';
import 'package:xtrim_ui/look.dart';
import 'package:xtrim_ui/surface.dart';

@JS('mountDrawing')
external JSFunction mountDrawing(
  JSObject iframe,
  JSString name,
  JSFunction receive,
);

Widget desktopMotion(Drawing drawing, Background style) =>
    DrawingSurface(drawing, style, (name, attach) => _WebDrawing(name, attach));

class _WebDrawing extends StatefulWidget {
  const _WebDrawing(this.name, this.attach);
  final String name;
  final void Function(MethodChannel) attach;
  @override
  State<_WebDrawing> createState() => _WebDrawingState();
}

class _WebDrawingState extends State<_WebDrawing> {
  static int _id = 0;
  final keyName = 'xtrim/background/${++_id}';
  late final bridge = MethodChannel(
    keyName,
    const StandardMethodCodec(),
    webPluginRegistrar,
  );
  JSFunction? _send;
  void _created(Object iframe) {
    if (!mounted) return;
    _send = mountDrawing(
      iframe as JSObject,
      widget.name.toJS,
      ((JSString message) {
        if (!mounted) return;
        final light = jsonDecode(message.toDart);
        bridge
            .invokeMethod<void>(light == null ? 'failed' : 'light', light)
            .ignore();
      }).toJS,
    );
    bridge.setMethodCallHandler((call) async {
      _send?.callAsFunction(null, jsonEncode(call.arguments).toJS);
      return null;
    });
    widget.attach(MethodChannel(keyName));
  }

  @override
  Widget build(BuildContext context) => HtmlElementView.fromTagName(
    tagName: 'iframe',
    onElementCreated: _created,
  );
  @override
  void dispose() {
    _send?.callAsFunction(null);
    bridge.setMethodCallHandler(null);
    super.dispose();
  }
}
