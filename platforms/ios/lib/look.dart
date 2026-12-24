import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

/// The two looks shared by the phone, tablet, TV and Mac apps, on the same pages.
///
/// The first comes from Xtrim Pro: black, white and grey, corners cut at the
/// top right and bottom left, and slanted marks that always show something.
/// Colour is for trouble only. The plain one has round corners and dots, and
/// green for what works.
class Look extends ThemeExtension<Look> {
  const Look(this.plain);
  final bool plain;

  OutlinedBorder _corner(double cut, double round) => plain
      ? RoundedRectangleBorder(borderRadius: BorderRadius.circular(round))
      : BeveledRectangleBorder(
          borderRadius: BorderRadius.only(
            topRight: Radius.circular(cut),
            bottomLeft: Radius.circular(cut),
          ),
        );

  /// Pro's three sizes: windows, cards, and what can be pressed.
  OutlinedBorder get panel => _corner(22, 16);
  OutlinedBorder get card => _corner(12, 10);
  OutlinedBorder get control => _corner(8, 10);

  /// Addresses and measurements.
  TextStyle get figures => plain
      ? const TextStyle(fontFeatures: [FontFeature.tabularFigures()])
      : const TextStyle(
          fontFamily: 'Menlo',
          fontFamilyFallback: ['monospace'],
          letterSpacing: -.3,
        );

  @override
  Look copyWith() => this;

  @override
  Look lerp(Look? other, double t) => t < .5 ? this : other ?? this;
}

/// Whether this device uses the plain look. The host remembers it.
final plainLook = ValueNotifier(false);
const _host = MethodChannel('xtrim/look');

Future<void> loadLook() async {
  try {
    plainLook.value = await _host.invokeMethod<bool>('plain') ?? false;
  } on MissingPluginException {
    // Only tests have no host.
  }
}

/// Chooses the look, in the settings of every app.
class LookSwitch extends StatelessWidget {
  const LookSwitch(this.label, {super.key, this.icon});
  final String label;
  final Widget? icon;

  @override
  Widget build(BuildContext context) => ValueListenableBuilder(
    valueListenable: plainLook,
    builder: (context, plain, _) => SwitchListTile.adaptive(
      secondary: icon,
      title: Text(label),
      value: plain,
      activeTrackColor: context.live,
      activeThumbColor: context.thumb,
      onChanged: (value) {
        plainLook.value = value;
        _host.invokeMethod<void>('plain', value).ignore();
      },
    ),
  );
}

ThemeData appearance(Brightness brightness, {bool plain = false}) {
  final look = Look(plain);
  final dark = brightness == Brightness.dark;
  final ink = dark ? const Color(0xfff2f2f3) : const Color(0xff1b1b1d);
  final page = switch ((plain, dark)) {
    (false, true) => const Color(0xff101114),
    (false, false) => const Color(0xfff1f2f4),
    (true, true) => const Color(0xff18181a),
    (true, false) => const Color(0xfff5f5f7),
  };
  final surface = !dark
      ? Colors.white
      : plain
      ? const Color(0xff242427)
      : const Color(0xff1c1d21);
  final live = !plain
      ? ink
      : dark
      ? const Color(0xff34c065)
      : const Color(0xff1f9d4d);
  const height = Size(0, 48);
  return ThemeData(
    brightness: brightness,
    extensions: [look],
    scaffoldBackgroundColor: page,
    colorScheme: ColorScheme.fromSeed(
      seedColor: ink,
      brightness: brightness,
      primary: ink,
      onPrimary: page,
      secondary: live,
      error: dark ? const Color(0xffff6b5c) : const Color(0xffc73329),
      surface: surface,
      onSurface: ink,
      onSurfaceVariant: ink.withValues(alpha: .66),
      surfaceTint: Colors.transparent,
    ),
    dividerTheme: DividerThemeData(
      color: ink.withValues(alpha: .09),
      space: 1,
      thickness: 1,
    ),
    appBarTheme: AppBarTheme(backgroundColor: page, scrolledUnderElevation: 0),
    dialogTheme: DialogThemeData(backgroundColor: page, shape: look.panel),
    bottomSheetTheme: BottomSheetThemeData(
      backgroundColor: page,
      shape: plain
          ? const RoundedRectangleBorder(
              borderRadius: BorderRadius.vertical(top: Radius.circular(22)),
            )
          : const BeveledRectangleBorder(
              borderRadius: BorderRadius.only(topRight: Radius.circular(22)),
            ),
    ),
    popupMenuTheme: PopupMenuThemeData(color: surface, shape: look.control),
    listTileTheme: ListTileThemeData(
      contentPadding: const EdgeInsets.symmetric(horizontal: 16),
      iconColor: ink.withValues(alpha: .62),
    ),
    filledButtonTheme: FilledButtonThemeData(
      style: FilledButton.styleFrom(shape: look.control, minimumSize: height),
    ),
    outlinedButtonTheme: OutlinedButtonThemeData(
      style: OutlinedButton.styleFrom(
        shape: look.control,
        minimumSize: height,
        foregroundColor: ink,
        backgroundColor: ink.withValues(alpha: .08),
        side: BorderSide.none,
      ),
    ),
    textButtonTheme: TextButtonThemeData(
      style: TextButton.styleFrom(shape: look.control),
    ),
  );
}

extension Tones on BuildContext {
  Color get ink => Theme.of(this).colorScheme.onSurface;
  Color get muted => Theme.of(this).colorScheme.onSurfaceVariant;
  Look get look => Theme.of(this).extension<Look>()!;

  /// What works, and the knob of a switch that is on.
  Color get live => Theme.of(this).colorScheme.secondary;
  Color get thumb =>
      look.plain ? Colors.white : Theme.of(this).colorScheme.onPrimary;
}

Path _slant(double width, double height, [double lean = 0]) => Path()
  ..moveTo(-width / 2, -height / 2)
  ..lineTo(width / 2 - lean, -height / 2)
  ..lineTo(width / 2, height / 2)
  ..lineTo(-width / 2 + lean, height / 2)
  ..close();

/// Solid while a device is online, an outline when it is not.
class Mark extends StatelessWidget {
  const Mark(this.on, {super.key, this.color});
  final bool on;
  final Color? color;

  @override
  Widget build(BuildContext context) => CustomPaint(
    size: const Size(12, 8),
    painter: _MarkPainter(
      color ?? (on ? context.live : context.muted),
      on,
      context.look.plain,
    ),
  );
}

class _MarkPainter extends CustomPainter {
  const _MarkPainter(this.color, this.on, this.round);
  final Color color;
  final bool on, round;

  @override
  void paint(Canvas canvas, Size size) {
    canvas.translate(size.width / 2, size.height / 2);
    canvas.drawPath(
      round
          ? (Path()..addOval(
              Rect.fromCircle(center: Offset.zero, radius: size.height / 2),
            ))
          : _slant(size.width, size.height, 4),
      Paint()
        ..color = color
        ..style = on ? PaintingStyle.fill : PaintingStyle.stroke,
    );
  }

  @override
  bool shouldRepaint(_MarkPainter old) =>
      old.color != color || old.on != on || old.round != round;
}

/// Pro's eight steps for a rate in KB/s, from 0.1 KB/s to 10 MB/s.
int level(double? rate) => rate == null || rate <= .1
    ? 0
    : ((math.log(rate) / math.ln10 + 1) * 8 / 5).ceil().clamp(1, 8);

/// Pro's two crossed blades. The wide one is what arrives and the narrow one
/// what leaves; each grows with its rate. Outlines while nothing is connected.
class Blades extends StatefulWidget {
  const Blades({
    super.key,
    this.on = false,
    this.moving = false,
    this.down = 0,
    this.up = 0,
    this.size = const Size(180, 104),
  });
  final bool on, moving;
  final int down, up;
  final Size size;

  @override
  State<Blades> createState() => _BladesState();
}

class _BladesState extends State<Blades> with SingleTickerProviderStateMixin {
  late final _turn = AnimationController(
    vsync: this,
    duration: const Duration(milliseconds: 900),
  );

  void _run() => widget.moving ? _turn.repeat(reverse: true) : _turn.stop();

  @override
  void initState() {
    super.initState();
    _run();
  }

  @override
  void didUpdateWidget(Blades old) {
    super.didUpdateWidget(old);
    if (old.moving != widget.moving) _run();
  }

  @override
  void dispose() {
    _turn.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => TweenAnimationBuilder(
    tween: Tween(end: Offset(widget.down.toDouble(), widget.up.toDouble()) / 8),
    duration: const Duration(milliseconds: 300),
    builder: (context, rate, _) => CustomPaint(
      size: widget.size,
      painter: _BladesPainter(
        context.ink,
        widget.on,
        rate,
        widget.moving ? _turn : null,
      ),
    ),
  );
}

class _BladesPainter extends CustomPainter {
  const _BladesPainter(this.ink, this.on, this.rate, this.turn)
    : super(repaint: turn);
  final Color ink;
  final bool on;
  final Offset rate;
  final Animation<double>? turn;

  @override
  void paint(Canvas canvas, Size size) {
    // Pro's drawing is 277 units wide with both blades at full length.
    final unit = size.width / 277;
    canvas.translate(size.width / 2, size.height / 2);
    void blade(double angle, double length, double width, double shade) {
      canvas.save();
      canvas.rotate(angle);
      final shape = _slant(length * unit, width * unit, width * unit * .6);
      final sweep = turn?.value;
      if (on || sweep != null) {
        canvas.drawPath(
          shape,
          Paint()..color = ink.withValues(alpha: shade * (on ? 1 : sweep!)),
        );
      }
      if (!on) {
        canvas.drawPath(
          shape,
          Paint()
            ..style = PaintingStyle.stroke
            ..color = ink.withValues(alpha: .5),
        );
      }
      canvas.restore();
    }

    final still = !on;
    blade(.72, still ? 150 : 90 + 110 * rate.dy, 18, .6);
    blade(-.31, still ? 240 : 120 + 157 * rate.dx, 34, .88);
  }

  @override
  bool shouldRepaint(_BladesPainter old) =>
      old.ink != ink || old.on != on || old.rate != rate || old.turn != turn;
}

/// What arrives and leaves this device right now, in KB/s.
class Traffic extends StatelessWidget {
  const Traffic({
    super.key,
    required this.labels,
    required this.down,
    required this.up,
  });
  final (String, String) labels;
  final double? down, up;

  Widget _reading(BuildContext context, String label, double? rate) {
    final big = rate != null && rate >= 1000;
    final steps = level(rate);
    return Column(
      children: [
        Row(
          crossAxisAlignment: CrossAxisAlignment.baseline,
          textBaseline: TextBaseline.alphabetic,
          children: [
            Expanded(
              child: Text(
                label,
                style: TextStyle(fontSize: 13, color: context.muted),
              ),
            ),
            Text(
              rate == null
                  ? '—'
                  : (big ? rate / 1000 : rate).toStringAsFixed(1),
              style: context.look.figures.copyWith(fontSize: 18),
            ),
            const SizedBox(width: 6),
            Text(
              big ? 'MB/s' : 'KB/s',
              style: context.look.figures.copyWith(
                fontSize: 11,
                color: context.muted,
              ),
            ),
          ],
        ),
        if (!context.look.plain) const SizedBox(height: 5),
        if (!context.look.plain)
          Row(
            children: [
              for (var i = 0; i < 8; i++) ...[
                if (i > 0) const SizedBox(width: 3),
                Expanded(
                  child: Container(
                    height: 3,
                    color: context.ink.withValues(alpha: i < steps ? .8 : .12),
                  ),
                ),
              ],
            ],
          ),
      ],
    );
  }

  @override
  Widget build(BuildContext context) => Group(
    children: [
      Padding(
        padding: const EdgeInsets.fromLTRB(12, 16, 18, 16),
        child: Row(
          children: [
            if (!context.look.plain)
              ExcludeSemantics(
                child: Blades(
                  on: true,
                  down: level(down),
                  up: level(up),
                  size: const Size(124, 84),
                ),
              ),
            SizedBox(width: context.look.plain ? 4 : 18),
            Expanded(
              child: Column(
                children: [
                  _reading(context, labels.$1, down),
                  const SizedBox(height: 14),
                  _reading(context, labels.$2, up),
                ],
              ),
            ),
          ],
        ),
      ),
    ],
  );
}

/// Lines that belong together, on one surface with thin rules between them.
class Group extends StatelessWidget {
  const Group({super.key, required this.children, this.indent = 16});
  final List<Widget> children;
  final double indent;

  @override
  Widget build(BuildContext context) => Material(
    color: Theme.of(context).colorScheme.surface,
    shape: context.look.card,
    clipBehavior: Clip.antiAlias,
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        for (final (i, child) in children.indexed) ...[
          if (i > 0) Divider(height: 1, indent: indent),
          child,
        ],
      ],
    ),
  );
}

/// A name and its value on one line of a [Group].
class Fact extends StatelessWidget {
  const Fact(this.label, this.value, {super.key});
  final String label, value;

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 13),
    child: Row(
      children: [
        Expanded(
          child: Text(label, style: TextStyle(color: context.muted)),
        ),
        Text(value, style: context.look.figures.copyWith(fontSize: 13)),
      ],
    ),
  );
}

/// The only thing on the page while there is nothing to show yet: what is
/// going on, and what to do about it.
class Moment extends StatelessWidget {
  const Moment({
    super.key,
    this.moving = false,
    required this.title,
    this.text = '',
    this.children = const [],
  });
  final bool moving;
  final String title, text;
  final List<Widget> children;

  @override
  Widget build(BuildContext context) => Center(
    child: SingleChildScrollView(
      padding: const EdgeInsets.all(24),
      child: ConstrainedBox(
        constraints: const BoxConstraints(maxWidth: 320),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Center(
              child: ExcludeSemantics(
                child: !context.look.plain
                    ? Blades(moving: moving)
                    : SizedBox.square(
                        dimension: 40,
                        child: moving
                            ? const Padding(
                                padding: EdgeInsets.all(6),
                                child: CircularProgressIndicator(
                                  strokeWidth: 2.5,
                                ),
                              )
                            : Icon(
                                Icons.power_settings_new_rounded,
                                size: 40,
                                color: context.muted,
                              ),
                      ),
              ),
            ),
            const SizedBox(height: 20),
            Text(
              title,
              textAlign: TextAlign.center,
              style: const TextStyle(fontSize: 22, fontWeight: FontWeight.w700),
            ),
            if (text.isNotEmpty) ...[
              const SizedBox(height: 8),
              Text(
                text,
                textAlign: TextAlign.center,
                style: TextStyle(color: context.muted, height: 1.5),
              ),
            ],
            if (children.isNotEmpty) const SizedBox(height: 24),
            ...children,
          ],
        ),
      ),
    ),
  );
}
