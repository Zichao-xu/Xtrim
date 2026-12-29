// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';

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
