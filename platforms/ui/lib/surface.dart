// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'drawing.dart';
import 'look.dart';

/// A drawing has no focus, semantics, touch input or app permissions.
/// Leave the original Flutter page tree mounted when changing drawings.
typedef SurfaceBuilder =
    Widget Function(String name, void Function(MethodChannel channel) attach);

class DrawingSurface extends StatefulWidget {
  DrawingSurface(this.drawing, this.style, this.surface)
    : super(key: ValueKey(style));
  final SurfaceBuilder surface;
  final Drawing drawing;
  final Background style;
  @override
  State<DrawingSurface> createState() => _MotionState();
}

class _MotionState extends State<DrawingSurface> with WidgetsBindingObserver {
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
    if (state == AppLifecycleState.resumed ||
        state == AppLifecycleState.inactive) {
      _schedule();
      WidgetsBinding.instance.ensureVisualUpdate();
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

  void _created(MethodChannel channel) {
    if (!mounted) return;
    _channel = channel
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
    final zh = Localizations.localeOf(context).languageCode == 'zh';
    ScaffoldMessenger.maybeOf(context)?.showSnackBar(
      SnackBar(
        content: Text(
          zh
              ? '动态背景暂时不可用，已恢复原版。'
              : 'Background unavailable. Restored the original.',
        ),
      ),
    );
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
          // A visible inactive window still needs a complete initial frame.
          still:
              MediaQuery.disableAnimationsOf(context) ||
              life == AppLifecycleState.inactive,
          paused:
              life == AppLifecycleState.hidden ||
              life == AppLifecycleState.paused ||
              life == AppLifecycleState.detached,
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
  Widget build(BuildContext context) => ExcludeSemantics(
    child: IgnorePointer(
      child: ExcludeFocus(child: widget.surface(widget.style.name, _created)),
    ),
  );
}
