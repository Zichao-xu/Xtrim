// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart';

import 'drawing.dart';
import 'look.dart';

export 'drawing.dart' show Scene, Activity;

/// Where the camera stands. Every page shows the same drawing from its own
/// place; offsets are in radii of the dial as it is at [home].
enum Shot {
  home(0, 0, 1, 1, 1),

  /// Before this device has joined there is only one blade: half an X.
  alone(0, 0, 1, 1, 0),

  /// Close to one blade: one device.
  close(.42, .38, 2.3, 1, 0),

  /// The narrow blade, which leads out.
  out(.11, -.48, 1.6, 0, 1),

  /// The whole drawing from afar.
  far(-.12, .05, .4, 1, 1);

  const Shot(this.x, this.y, this.zoom, this.wide, this.narrow);
  final double x, y, zoom, wide, narrow;
}

/// The one drawing behind every page: a dial cut off by the right edge, and
/// two crossed blades that run out over that edge, on an even field of dots.
/// Outlines while nothing is connected; the wide blade fills first while it
/// connects. Then the wide blade is what arrives and the narrow one what
/// leaves: the higher the rate, the closer to the rim. Light runs along both
/// when a rate moves a step; otherwise the stage rests.
///
/// It lies below the navigator. Pages have no background; each one aims the
/// camera, and the app says what is connected.
class Stage extends StatefulWidget {
  const Stage({super.key, required this.child, this.motion});

  /// Only a host with a native background renderer supplies this builder.
  final Widget Function(Drawing, Background)? motion;
  final Widget child;

  static StageState? of(BuildContext context) =>
      context.findAncestorStateOfType<StageState>();

  @override
  State<Stage> createState() => StageState();
}

class StageState extends State<Stage> with SingleTickerProviderStateMixin {
  late final Ticker _ticker = createTicker(_tick);
  final _frame = _Frame();
  final drawing = Drawing();
  late final List<double> _speed = List.filled(_frame.values.length, 0);
  Duration _last = Duration.zero;
  Offset _lean = Offset.zero;
  bool _still = false, _aimed = false;

  bool _on = false, _busy = false;
  double? _down, _up;
  Shot _shot = Shot.home;
  double _x = 0, _y = 0, _r = 1;

  List<double> get _goal => [
    _on || _busy ? 1 : 0,
    _on ? 1 : 0,
    // Lengths of the blades, in radii. Only the home page is a gauge.
    _on && _shot == Shot.home
        ? .36 + .57 * level(_down) / 8
        : _shot == Shot.close
        ? .95 // past the edge of a phone
        : .86,
    _on && _shot == Shot.home ? .36 + .57 * level(_up) / 8 : .62,
    // In hundreds, to settle like the others.
    (_x + _r * _shot.x) / 100,
    (_y + _r * _shot.y) / 100,
    _r * _shot.zoom / 100,
    _shot.wide,
    _shot.narrow,
    _busy ? 1 : 0,
    _lean.dx,
    _lean.dy,
  ];

  /// [rect] is the part of the window the page draws the stage in, down to
  /// where its plate begins.
  void aim(Shot shot, Rect rect) {
    final x = rect.left + rect.width * .87, y = rect.bottom * .51;
    final r = math.min(rect.width * .65, rect.bottom * .93);
    if (_aimed && shot == _shot && x == _x && y == _y && r == _r) return;
    _shot = shot;
    _x = x;
    _y = y;
    _r = r;
    if (!_aimed) _frame.values = _goal; // begin in place
    _aimed = true;
    _wake();
  }

  /// What is connected, and the rates in KB/s.
  void show({
    required bool on,
    required bool busy,
    double? down,
    double? up,
    Activity activity = Activity.off,
  }) {
    drawing
      ..activity = activity
      ..down = level(down)
      ..up = level(up);
    drawing.changed?.call();
    final stepped = level(down) != level(_down) || level(up) != level(_up);
    if (on && stepped && !_still && _frame.flow == 0) _frame.flow = 1;
    final same = on == _on && busy == _busy && !stepped;
    _on = on;
    _busy = busy;
    _down = down;
    _up = up;
    if (!same) _wake();
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    // The plain look has no stage, so nothing needs to move.
    _still =
        MediaQuery.disableAnimationsOf(context) ||
        context.look.plain ||
        context.look.background != Background.original;
    if (context.look.background == Background.original) drawing.clear();
    if (_still) {
      _ticker.stop();
      _frame.age = 9;
    }
    _wake();
  }

  @override
  void dispose() {
    _ticker.dispose();
    _frame.dispose();
    drawing.light.dispose();
    super.dispose();
  }

  void _wake() {
    if (_still) {
      _frame.values = _goal;
      _frame.changed();
    } else if (!_ticker.isActive) {
      _last = Duration.zero;
      _ticker.start();
    }
  }

  void _tick(Duration now) {
    final dt = math.min((now - _last).inMicroseconds / 1e6, .1);
    _last = now;
    final goal = _goal, values = [..._frame.values];
    var moving = _busy || _frame.age < 1.2 || _frame.flow > 0;
    // A light spring, in steps small enough to stay stable on slow frames.
    for (var left = dt; left > 0; left -= .01) {
      final h = math.min(left, .01);
      for (var i = 0; i < goal.length; i++) {
        _speed[i] += ((goal[i] - values[i]) * 90 - _speed[i] * 17) * h;
        values[i] += _speed[i] * h;
      }
    }
    for (var i = 0; i < goal.length; i++) {
      if ((goal[i] - values[i]).abs() > .002 || _speed[i].abs() > .02) {
        moving = true;
      } else {
        values[i] = goal[i];
        _speed[i] = 0;
      }
    }
    _frame
      ..values = values
      ..age += dt
      ..flow = math.max(0, _frame.flow - dt / .95)
      ..sweep = _busy ? (_frame.sweep + dt / 1.8) % 1 : _frame.sweep
      ..changed();
    if (!moving) _ticker.stop();
  }

  void _point(Offset at) {
    if (_still) return;
    final size = context.size!;
    _lean = Offset(
      (at.dx / size.width * 2 - 1).clamp(-1, 1),
      (at.dy / size.height * 2 - 1).clamp(-1, 1),
    );
    _wake();
  }

  void _rest() {
    _lean = Offset.zero;
    _wake();
  }

  @override
  Widget build(BuildContext context) => MouseRegion(
    onHover: (e) => _point(e.localPosition),
    onExit: (_) => _rest(),
    child: Listener(
      onPointerMove: (e) => _point(e.localPosition),
      onPointerUp: (_) => _rest(),
      onPointerCancel: (_) => _rest(),
      child: ColoredBox(
        color: Theme.of(context).scaffoldBackgroundColor,
        child: Stack(
          fit: StackFit.expand,
          children: [
            if (context.look.background != Background.original && widget.motion != null)
              widget.motion!(drawing, context.look.background)
            else if (!context.look.plain)
              IgnorePointer(
                child: RepaintBoundary(
                  child: CustomPaint(
                    painter: _StagePainter(
                      context.ink,
                      Theme.of(context).scaffoldBackgroundColor,
                      Theme.of(context).brightness == Brightness.dark ? 1 : .65,
                      _frame,
                    ),
                  ),
                ),
              ),
            NotificationListener<ScrollNotification>(
              onNotification: (_) {
                drawing.changed?.call();
                return false;
              },
              child: widget.child,
            ),
          ],
        ),
      ),
    ),
  );
}

/// What one frame shows. [age] is the seconds since the stage appeared.
class _Frame extends ChangeNotifier {
  List<double> values = List.filled(12, 0);
  double age = 0, sweep = 0, flow = 0;
  void changed() => notifyListeners();
}

class _StagePainter extends CustomPainter {
  _StagePainter(this.ink, this.page, this.weight, this.frame)
    : super(repaint: frame);
  final Color ink, page;

  /// Of the filled blades. Even the brightest stays below the faintest text.
  final double weight;
  final _Frame frame;

  static double _ease(double t) =>
      1 - math.pow(1 - t.clamp(0.0, 1.0), 4).toDouble();

  @override
  void paint(Canvas canvas, Size size) {
    final [fill, fill2, long, long2, cx, cy, radius, wide, narrow, busy, x, y] =
        frame.values;
    final r = radius * 100, centre = Offset(cx * 100, cy * 100);
    if (r <= 0) return;
    final pen = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1;
    Paint tone(double alpha) =>
        pen..color = ink.withValues(alpha: alpha.clamp(0.0, 1.0));

    canvas.clipRect(Offset.zero & size);
    final arrive = _ease(frame.age / .9);

    // The far plane: an even field of dots, against the pointer.
    const step = 36.0;
    final dot = Paint()..color = ink.withValues(alpha: .16 * arrive);
    for (var i = -step / 2; i < size.width + step; i += step) {
      for (var j = -step / 2; j < size.height + step; j += step) {
        canvas.drawCircle(Offset(i - x * 8, j - y * 6), .8, dot);
      }
    }

    // The dial.
    canvas.translate(centre.dx, centre.dy);
    canvas.save();
    canvas.translate(-x * 5, -y * 4);
    canvas.drawArc(
      Rect.fromCircle(center: Offset.zero, radius: r),
      math.pi / 2,
      2 * math.pi * arrive,
      false,
      tone(.24),
    );
    for (var i = 0; i < 24; i++) {
      final a = i * math.pi / 12 - math.pi / 2;
      final shown = _ease((frame.age - i * .02) / .5);
      // While connecting, light runs around the dial.
      final glow = busy * math.max(0, 1 - (frame.sweep - i / 24) % 1 * 3.2);
      canvas.drawLine(
        Offset.fromDirection(a, r * (i % 6 == 0 ? .91 : .95)),
        Offset.fromDirection(a, r * .985),
        tone((.24 + .3 * glow) * shown),
      );
    }
    canvas.restore();

    void blade({
      required double angle,
      required double width,
      required double length,
      required double there,
      required double filled,
      required double depth,
      required double delay,
      required bool inward,
    }) {
      if (there < .01) return;
      final shown = there.clamp(0.0, 1.0);
      final solid = filled.clamp(0.0, 1.0);
      final grow = _ease((frame.age - delay) / .7);
      canvas.save();
      canvas.translate(x * 6 * depth, y * 5 * depth);
      canvas.rotate(angle + x * .02 * depth);
      final h = r * width, tail = -r * (length - .8 * (1 - grow));
      final reach = size.longestSide * 2 + r;
      // Cut upright, whatever the angle.
      final slope = 2 * h * math.tan(angle);
      final shape = Path()
        ..moveTo(tail, -h)
        ..lineTo(reach, -h)
        ..lineTo(reach, h)
        ..lineTo(tail + slope, h)
        ..close();
      // Solid, with a gap around it, so the two never run together.
      canvas.drawPath(shape, Paint()..color = page.withValues(alpha: shown));
      canvas.drawPath(
        shape,
        Paint()
          ..style = PaintingStyle.stroke
          ..strokeWidth = r * .035 * solid
          ..color = page.withValues(alpha: solid > .01 ? shown : 0),
      );
      // Fainter the closer the camera, as it covers more of the page.
      final near = weight * shown * grow / math.sqrt(math.max(1, r / 260));
      Color lit(double alpha) =>
          ink.withValues(alpha: (alpha * near).clamp(0.0, 1.0));
      canvas.drawPath(
        shape,
        Paint()
          ..shader = LinearGradient(
            colors: [lit(.2 * solid), lit(.08 * solid)],
          ).createShader(Rect.fromLTRB(tail, -h, r * 1.3, h)),
      );
      final t = busy > .5 ? frame.sweep : 1 - frame.flow;
      final light = busy > .5 ? .16 * solid : (frame.flow > 0 ? .1 : 0.0);
      if (light > 0) {
        final band = Rect.fromCenter(
          center: Offset(tail + r * 2.4 * (inward ? 1 - t : t), 0),
          width: r * .8,
          height: h * 2,
        );
        canvas.save();
        canvas.clipPath(shape);
        canvas.drawRect(
          band,
          Paint()
            ..shader = LinearGradient(
              colors: [lit(0), lit(light), lit(0)],
            ).createShader(band),
        );
        canvas.restore();
      }
      canvas.drawPath(shape, tone(.34 * (1 - solid) * shown * grow));
      canvas.restore();
    }

    blade(
      angle: -35 * math.pi / 180,
      width: .052,
      length: long2,
      there: narrow,
      filled: fill2,
      depth: -1,
      delay: .16,
      inward: false,
    );
    blade(
      angle: 28 * math.pi / 180,
      width: .12,
      length: long,
      there: wide,
      filled: fill,
      depth: 1,
      delay: .06,
      inward: true,
    );
  }

  @override
  bool shouldRepaint(_StagePainter old) =>
      old.ink != ink ||
      old.page != page ||
      old.weight != weight ||
      old.frame != frame;
}
