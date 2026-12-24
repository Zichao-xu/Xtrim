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
        backgroundColor: Color.alphaBlend(ink.withValues(alpha: .08), page),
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
    final plain = context.look.plain;
    final name = Text(
      label,
      style: TextStyle(fontSize: 13, color: context.muted),
    );
    final value = [
      Text(
        rate == null ? '—' : (big ? rate / 1000 : rate).toStringAsFixed(1),
        style: context.look.figures.copyWith(fontSize: plain ? 18 : 24),
      ),
      const SizedBox(width: 6),
      Text(
        big ? 'MB/s' : 'KB/s',
        style: context.look.figures.copyWith(
          fontSize: 11,
          color: context.muted,
        ),
      ),
    ];
    Widget line(List<Widget> children) => Row(
      crossAxisAlignment: CrossAxisAlignment.baseline,
      textBaseline: TextBaseline.alphabetic,
      mainAxisSize: plain ? MainAxisSize.max : MainAxisSize.min,
      children: children,
    );
    if (plain) return line([Expanded(child: name), ...value]);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        name,
        FittedBox(fit: BoxFit.scaleDown, child: line(value)),
        const SizedBox(height: 5),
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
  Widget build(BuildContext context) {
    final readings = [
      _reading(context, labels.$1, down),
      _reading(context, labels.$2, up),
    ];
    if (context.look.plain) {
      return Group(
        children: [
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 16),
            child: Column(
              children: [
                readings.first,
                const SizedBox(height: 14),
                readings.last,
              ],
            ),
          ),
        ],
      );
    }
    // On the page itself: the stage behind it shows the same two rates.
    return Padding(
      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 12),
      child: LayoutBuilder(
        builder: (context, box) {
          // Large text needs a line for each: 999.9 KB/s is 110 wide.
          final wide = MediaQuery.textScalerOf(context).scale(110);
          return wide > (box.maxWidth - 28) / 2
              ? Column(
                  children: [
                    readings.first,
                    const SizedBox(height: 14),
                    readings.last,
                  ],
                )
              : Row(
                  children: [
                    Expanded(child: readings.first),
                    const SizedBox(width: 28),
                    Expanded(child: readings.last),
                  ],
                );
        },
      ),
    );
  }
}

/// Lines that belong together, on one surface with thin rules between them.
class Group extends StatelessWidget {
  const Group({
    super.key,
    required this.children,
    this.indent = 16,
    this.inverse = false,
  });
  final List<Widget> children;
  final double indent;

  /// Light on a dark page and dark on a light one, for the one card that
  /// decides where all traffic goes. The plain look has no such card.
  final bool inverse;

  @override
  Widget build(BuildContext context) => !inverse || context.look.plain
      ? _card(context, context.look.plain ? 1 : .86)
      : Theme(
          data: appearance(
            Theme.of(context).brightness == Brightness.dark
                ? Brightness.light
                : Brightness.dark,
          ),
          child: Builder(builder: (context) => _card(context, 1)),
        );

  Widget _card(BuildContext context, double alpha) => Material(
    color: Theme.of(context).colorScheme.surface.withValues(alpha: alpha),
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
  Widget build(BuildContext context) => Align(
    // Below the crossing of the blades on the stage.
    alignment: Alignment(0, context.look.plain ? 0 : .7),
    child: SingleChildScrollView(
      padding: const EdgeInsets.all(24),
      child: ConstrainedBox(
        constraints: const BoxConstraints(maxWidth: 320),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (context.look.plain)
              Center(
                child: ExcludeSemantics(
                  child: SizedBox.square(
                    dimension: 40,
                    child: moving
                        ? const Padding(
                            padding: EdgeInsets.all(6),
                            child: CircularProgressIndicator(strokeWidth: 2.5),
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
