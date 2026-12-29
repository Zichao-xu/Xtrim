// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:xtrim_ui/drawing.dart';
import 'package:xtrim_ui/look.dart';

/// A drawing has no focus, semantics, touch input or app permissions.
/// Leave the original Flutter page tree mounted when changing drawings.
class Motion extends StatefulWidget {
  Motion(this.drawing, this.style) : super(key: ValueKey(style));
  final Drawing drawing;
  final Background style;
  @override
  State<Motion> createState() => _MotionState();
}

class _MotionState extends State<Motion> with WidgetsBindingObserver {
  static const type = 'xtrim/background';
  MethodChannel? _channel;
  bool _scheduled = false;
  Map<String, Object>? _last;

  @override
  void initState() {
    super.initState();
    widget.drawing.changed = _schedule;
    WidgetsBinding.instance.addObserver(this);
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    _schedule();
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    // A paused app may have no more frames in which to tell the renderer.
    if (state == AppLifecycleState.resumed) {
      _schedule();
    } else if (_last != null) {
      _send({..._last!, 'paused': true, 'light': false});
    }
  }

  @override
  void dispose() {
    WidgetsBinding.instance.removeObserver(this);
    if (widget.drawing.changed == _schedule) widget.drawing.changed = null;
    _channel?.setMethodCallHandler(null);
    super.dispose();
  }

  void _created(int id) {
    if (!mounted) return;
    _channel = MethodChannel('$type/$id')
      ..setMethodCallHandler((call) async {
        if (call.method == 'failed') _fallback();
        if (call.method != 'light' || _last?['light'] != true) return;
        final values = call.arguments;
        if (values is! List ||
            values.length != (widget.style == Background.accord ? 4 : 23) ||
            !values.every((v) => v is num && v.isFinite)) {
          return;
        }
        widget.drawing.light.value = [for (final num n in values) n.toDouble()];
      });
    _schedule();
    WidgetsBinding.instance.ensureVisualUpdate();
  }

  void _fallback() {
    if (!mounted || background.value != widget.style) return;
    chooseBackground(Background.original);
    ScaffoldMessenger.maybeOf(
      context,
    )?.showSnackBar(const SnackBar(content: Text('动态背景暂时不可用，已恢复原版。')));
  }

  void _schedule() {
    if (_scheduled || _channel == null) return;
    _scheduled = true;
    WidgetsBinding.instance.addPostFrameCallback((_) {
      _scheduled = false;
      if (!mounted || context.size == null || context.size!.isEmpty) return;
      final life = WidgetsBinding.instance.lifecycleState;
      _send(
        widget.drawing.snapshot(
          context.size!,
          dark: Theme.of(context).brightness == Brightness.dark,
          still: MediaQuery.disableAnimationsOf(context),
          paused: life != null && life != AppLifecycleState.resumed,
        ),
      );
    });
  }

  Future<void> _send(Map<String, Object> message) async {
    if (mapEquals(message, _last)) return;
    _last = message;
    if (message['light'] != true) widget.drawing.light.value = const [];
    try {
      await _channel!.invokeMethod<void>('update', message);
    } on PlatformException {
      _fallback();
    } on MissingPluginException {
      _fallback();
    }
  }

  @override
  Widget build(BuildContext context) {
    final name = widget.style.name;
    const codec = StandardMessageCodec();
    return ExcludeSemantics(
      child: IgnorePointer(
        child: ExcludeFocus(
          child: Theme.of(context).platform == TargetPlatform.iOS
              ? UiKitView(
                  viewType: type,
                  creationParams: name,
                  creationParamsCodec: codec,
                  onPlatformViewCreated: _created,
                )
              : AndroidView(
                  viewType: type,
                  creationParams: name,
                  creationParamsCodec: codec,
                  onPlatformViewCreated: _created,
                ),
        ),
      ),
    );
  }
}
