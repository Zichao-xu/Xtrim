import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart';

import 'look.dart';

/// Xtrim Pro's link stage as the background of the whole page: a large dial and
/// two crossed blades that run from its rim out over the right edge, on an even
/// field of dots. Outlines while nothing is connected; a sweep while it
/// connects; then the wide blade is what arrives and the narrow one what
/// leaves. At full rate a blade reaches the rim. Light runs along both when a
/// rate moves a step; otherwise the stage rests.
class Stage extends StatefulWidget {
  const Stage({
    super.key,
    required this.size,
    this.y,
    this.on = false,
    this.busy = false,
    this.down,
    this.up,
    required this.child,
  });

  /// The page, and how far down it the dial sits.
  final Size size;
  final double? y;
  final bool on, busy;

  /// KB/s.
  final double? down, up;

  final Widget child;

  @override
  State<Stage> createState() => _StageState();
}

class _StageState extends State<Stage> with SingleTickerProviderStateMixin {
  late final Ticker _ticker = createTicker(_tick);
  final _frame = _Frame();
  late final List<double> _speed = List.filled(_frame.values.length, 0);
  Duration _last = Duration.zero;
  Offset _lean = Offset.zero;
  bool _still = false;

  double get _radius =>
      math.min(widget.size.width * .62, widget.size.height * .42);

  List<double> get _goal => [
    widget.on ? 1 : 0,
    widget.busy ? 1 : 0,
    widget.on ? level(widget.down) / 8 : 0,
    widget.on ? level(widget.up) / 8 : 0,
    widget.size.width * .885 / 100,
    (widget.y ?? widget.size.height * (widget.on ? .52 : .4)) / 100,
    _radius / 100,
    _lean.dx,
    _lean.dy,
  ];

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    // The plain look has no stage, so nothing needs to move.
    _still = MediaQuery.disableAnimationsOf(context) || context.look.plain;
    if (_still) _ticker.stop();
    if (_frame.age == 0) {
      // Begin in place; only the drawing itself arrives.
      _frame.values = _goal;
      if (_still) _frame.age = 9;
    }
    _wake();
  }

  @override
  void didUpdateWidget(Stage old) {
    super.didUpdateWidget(old);
    final changed =
        level(widget.down) != level(old.down) ||
        level(widget.up) != level(old.up);
    if (widget.on && changed && !_still && _frame.flow == 0) _frame.flow = 1;
    _wake();
  }

  @override
  void dispose() {
    _ticker.dispose();
    _frame.dispose();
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
    var moving = widget.busy || _frame.age < 1.2 || _frame.flow > 0;
    // A light spring, in steps small enough to stay stable on slow frames.
    for (var left = dt; left > 0; left -= .01) {
      final h = math.min(left, .01);
      for (var i = 0; i < goal.length; i++) {
        _speed[i] += ((goal[i] - values[i]) * 90 - _speed[i] * 14) * h;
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
      ..sweep = widget.busy ? (_frame.sweep + dt / 1.8) % 1 : _frame.sweep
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
      child: Stack(
        fit: StackFit.expand,
        children: [
          if (!context.look.plain)
            IgnorePointer(
              child: RepaintBoundary(
                child: CustomPaint(
                  painter: _StagePainter(
                    context.ink,
                    Theme.of(context).scaffoldBackgroundColor,
                    _frame,
                  ),
                ),
              ),
            ),
          widget.child,
        ],
      ),
    ),
  );
}

/// What one frame shows. [age] is the seconds since the stage appeared.
class _Frame extends ChangeNotifier {
  List<double> values = List.filled(9, 0);
  double age = 0, sweep = 0, flow = 0;
  void changed() => notifyListeners();
}

class _StagePainter extends CustomPainter {
  _StagePainter(this.ink, this.page, this.frame) : super(repaint: frame);
  final Color ink, page;
  final _Frame frame;

  /// It is the background: even its brightest line stays below the page's
  /// faintest text.
  static const _weight = .36;

  static double _ease(double t) =>
      1 - math.pow(1 - t.clamp(0.0, 1.0), 4).toDouble();

  @override
  void paint(Canvas canvas, Size size) {
    final [on, busy, down, up, cx, cy, radius, x, y] = frame.values;
    final r = radius * 100, lean = Offset(x, y);
    final live = on.clamp(0.0, 1.0);
    final pen = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = .8;
    Paint tone(double alpha, [double width = .8]) => pen
      ..color = ink.withValues(alpha: alpha.clamp(0.0, 1.0) * _weight)
      ..strokeWidth = width;

    canvas.clipRect(Offset.zero & size);
    canvas.translate(cx * 100, cy * 100);
    final reach = size.longestSide * 1.5;
    final arrive = _ease(frame.age / .9);

    // The far plane: an even field of dots, against the pointer.
    canvas.save();
    canvas.translate(-x * 10, -y * 7);
    final step = r / 7;
    final dot = Paint();
    final left = (-(cx * 100) / step).floor() - 1;
    final top = (-(cy * 100) / step).floor() - 1;
    for (var i = left; i <= 4; i++) {
      for (var j = top; j * step < size.height - cy * 100 + step; j++) {
        dot.color = tone(.3 * arrive).color;
        canvas.drawCircle(Offset(i * step, j * step), .8, dot);
      }
    }
    canvas.restore();

    // The dial.
    canvas.save();
    canvas.translate(-x * 5, -y * 4);
    canvas.drawArc(
      Rect.fromCircle(center: Offset.zero, radius: r),
      math.pi / 2,
      2 * math.pi * arrive,
      false,
      tone(.6, 1.2),
    );
    for (var i = 0; i < 24; i++) {
      final a = i * math.pi / 12 - math.pi / 2;
      final shown = _ease((frame.age - i * .02) / .5);
      // While connecting, light runs around the dial.
      final glow = busy * math.max(0, 1 - (frame.sweep - i / 24) % 1 * 3.2);
      canvas.drawLine(
        Offset.fromDirection(a, r * (i % 3 == 0 ? .88 : .92)),
        Offset.fromDirection(a, r * .96),
        tone((.6 + .4 * glow) * shown, 1.2),
      );
    }
    canvas.restore();

    // [rim] is where the blade's own line meets the dial.
    void blade({
      required Offset at,
      required double angle,
      required double rim,
      required double rate,
      required double width,
      required double depth,
      required double shade,
      required double delay,
      required bool inward,
    }) {
      final grow = _ease((frame.age - delay) / .7);
      canvas.save();
      canvas.translate(
        r * (at.dx + lean.dx * .05 * depth),
        r * (at.dy + lean.dy * .035 * depth),
      );
      canvas.rotate(angle + lean.dx * .035 * depth);
      final tail = r * (rim + .6 * live * (1 - rate) + .8 * (1 - grow));
      final h = r * width;
      final shape = Path()
        ..moveTo(tail, -h)
        ..lineTo(reach, -h)
        ..lineTo(reach, h)
        ..lineTo(tail + h * 1.2, h)
        ..close();
      // Solid, so nothing behind shows through.
      canvas.drawPath(shape, Paint()..color = page);
      // Brightest at the rim, fading out towards the edge of the page.
      Color fill(double far) => ink.withValues(
        alpha: (.05 + shade * .3 * live * far + .06 * busy) * grow * _weight,
      );
      canvas.drawPath(
        shape,
        Paint()
          ..shader = LinearGradient(
            colors: [fill(1), fill(.25)],
          ).createShader(Rect.fromLTRB(tail, -h, r * 1.3, h)),
      );
      final t = busy > .5 ? frame.sweep : 1 - frame.flow;
      final light = busy > .5 ? .4 : (frame.flow > 0 ? .2 : 0.0);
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
              colors: [
                ink.withValues(alpha: 0),
                ink.withValues(alpha: light * _weight),
                ink.withValues(alpha: 0),
              ],
            ).createShader(band),
        );
        canvas.restore();
      }
      canvas.drawPath(shape, tone((.9 - .65 * live) * grow, 1));
      canvas.restore();
    }

    blade(
      at: const Offset(-.41, .23),
      angle: -.62,
      rim: -.5,
      rate: up,
      width: .045,
      depth: -1,
      shade: .55,
      delay: .16,
      inward: false,
    );
    blade(
      at: const Offset(-.69, -.29),
      angle: .49,
      rim: -.2,
      rate: down,
      width: .105,
      depth: 1.6,
      shade: 1,
      delay: .06,
      inward: true,
    );
  }

  @override
  bool shouldRepaint(_StagePainter old) =>
      old.ink != ink || old.page != page || old.frame != frame;
}
