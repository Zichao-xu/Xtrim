import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import 'look.dart';

enum Scene { dashboard, settings, guard, network }

enum Activity { alone, off, home, starting, waiting, up, send }

/// Input to one background, shared across the navigator. Only geometry,
/// page identity and two coarse rate steps cross the platform boundary.
class Drawing {
  Scene scene = Scene.dashboard;
  Activity activity = Activity.alone;
  int down = 0, up = 0;
  double barBottom = 0;
  BuildContext? title, end;
  bool hasRows = false;
  VoidCallback? changed;
  final light = Light();

  void clear() {
    title = end = null;
  }

  Map<String, Object> snapshot(
    Size size, {
    required bool dark,
    required bool still,
    required bool paused,
  }) {
    double? edge(BuildContext? anchor, bool lower) {
      if (anchor == null || !anchor.mounted) return null;
      final box = anchor.findRenderObject();
      if (box is! RenderBox || !box.attached || !box.hasSize) return null;
      final y = box.localToGlobal(Offset(0, lower ? box.size.height : 0)).dy;
      return y.isFinite ? y.clamp(0.0, size.height) : null;
    }

    final dashboard = scene == Scene.dashboard;
    final flowing =
        dashboard && (activity == Activity.up || activity == Activity.send);
    return {
      'page': dashboard ? activity.name : scene.name,
      'down': flowing ? down : 0,
      'up': flowing ? up : 0,
      'dark': dark,
      'still': still,
      'paused': paused,
      'light': light.visible && !still && !paused,
      'width': size.width,
      'height': size.height,
      'barBottom': barBottom,
      'top': edge(title, false) ?? 0.0,
      'bottom': edge(end, hasRows) ?? size.height,
    };
  }
}

/// A drawing has no focus, semantics, touch input or app permissions.
/// Leave the original Flutter page tree mounted when changing drawings.
class Motion extends StatefulWidget {
  const Motion(this.drawing, this.style, {super.key});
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

/// Both finishes use the current physical simulation, independent of text
/// length or tap targets. A still control remains readable without a sample.
class Reflection extends CustomPainter {
  Reflection(this.light, this.green, this.dark) : super(repaint: light);
  final ValueNotifier<List<double>> light;
  final bool green, dark;

  static Shader heading(List<double> p, Rect r) {
    final x = r.left + 142 + (p.length == 4 ? 54 * p[0] - 38 * p[3] : 0);
    final a = p.length == 4 ? .37 * p[2] + .16 * p[3] : 0.0;
    return ui.Gradient.linear(
      Offset(x - 140, r.center.dy - 90 * a),
      Offset(x + 90, r.center.dy + 75 * a),
      const [
        Color(0xff0b2425),
        Color(0xff103936),
        Color(0xff17564b),
        Color(0xff0e3532),
      ],
      const [0, .41, .71, 1],
    );
  }

  @override
  void paint(Canvas canvas, Size size) {
    final p = light.value;
    final rect = Offset.zero & size;
    if (green) {
      final field = p.length == 4 ? p[0] : 0.0;
      final slope = p.length == 4 ? p[2] : 0.0;
      final travel = p.length == 4 ? p[3] : 0.0;
      final center = .62 + .075 * field + .04 * travel;

      final gradient = LinearGradient(
        colors: const [
          Color(0xff0a2827),
          Color(0xff0d3634),
          Color(0xff245c55),
          Color(0xff19443f),
          Color(0xff286356),
          Color(0xff103e3a),
        ],
        stops: const [0, .29, .53, .54, .67, 1],
        begin: Alignment(2 * center - 2.08, -2 - slope),
        end: Alignment(2 * center - .08, 2 + slope),
      );
      canvas.drawRect(rect, Paint()..shader = gradient.createShader(rect));
    } else if (p.length == 23) {
      // Derivative of the same cubic spline that carries the type.
      if (!p.any((pressure) => pressure.abs() >= 1 / 1024)) return;
      final colors = <Color>[];
      final ink = dark ? const Color(0xfff2f2f3) : const Color(0xff1b1b1d);
      double node(int i) => p[i.clamp(0, 22)];
      for (var i = 0; i <= 88; i++) {
        final s = i / 4, j = s.floor(), t = s - j, v = 1 - t;
        final a = node(j - 1), b = node(j), d = node(j + 1), f = node(j + 2);
        final slope =
            .5 * v * v * (b - a) +
            (.5 + t * v) * (d - b) +
            .5 * t * t * (f - d);
        final bend = v * (a - 2 * b + d) + t * (b - 2 * d + f);
        final ray = slope / .060;
        final h =
            (.56 * (3.4 * slope).clamp(-1, 1) +
                2.33 *
                    ray *
                    math.exp(-ray * ray) *
                    (4.2 * bend.abs()).clamp(0, 1)) *
            (math.min(s, 22 - s) / 2.7).clamp(0, 1);
        colors.add(
          Color.lerp(
            ink,
            (h > 0) == dark ? Colors.black : Colors.white,
            h.abs() * (h > 0 ? .092 : .042),
          )!,
        );
      }
      canvas.drawRect(
        rect,
        Paint()
          ..shader = LinearGradient(
            begin: const Alignment(-.42, -.64),
            end: const Alignment(.12, .64),
            colors: colors,
          ).createShader(rect),
      );
    }
  }

  @override
  bool shouldRepaint(Reflection old) =>
      light != old.light || green != old.green || dark != old.dark;
}

class Light extends ValueNotifier<List<double>> {
  Light() : super(const []);
  bool get visible => hasListeners;
}
