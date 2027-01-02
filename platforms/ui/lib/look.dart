// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

/// The two looks shared by the phone, tablet, TV and Mac apps, on the same pages.
///
/// The first comes from Xtrim Pro: black, white and grey, corners cut at the
/// top right and bottom left, and slanted marks that always show something.
/// Colour is for trouble only. The plain one has round corners and dots, and
/// green for what works.
class Look extends ThemeExtension<Look> {
  const Look(this.plain, this.background);
  final Background background;
  final bool plain;

  OutlinedBorder _corner(double cut, double round) => plain
      ? RoundedRectangleBorder(borderRadius: BorderRadius.circular(round))
      : BeveledRectangleBorder(
          borderRadius: BorderRadius.only(
            topRight: Radius.circular(cut),
            bottomLeft: Radius.circular(cut),
          ),
        );

  /// Windows, and what can be pressed in them.
  OutlinedBorder get panel => _corner(22, 16);
  OutlinedBorder get control => _corner(8, 10);

  @override
  Look copyWith() => this;

  @override
  Look lerp(Look? other, double t) => t < .5 ? this : other ?? this;
}

/// Whether this device uses the plain look. The host remembers it.
final plainLook = ValueNotifier(false);

enum Background {
  original('原版'),
  register('折返'),
  accord('风与界面');

  const Background(this.label);
  final String label;
}

final background = ValueNotifier(Background.original);
Background get activeBackground =>
    plainLook.value ? Background.original : background.value;
ThemeMode get appearanceMode =>
    activeBackground == Background.accord ? ThemeMode.light : ThemeMode.system;
ThemeData currentAppearance(Brightness brightness) =>
    appearance(brightness, plain: plainLook.value, drawing: activeBackground);
const _host = MethodChannel('xtrim/look');

Future<void> chooseBackground(Background choice) async {
  background.value = choice;
  await _host.invokeMethod<void>('background', choice.name);
}

Future<void> loadLook() async {
  try {
    plainLook.value = await _host.invokeMethod<bool>('plain') ?? false;
    final name = await _host.invokeMethod<Object>('background');
    background.value =
        Background.values.where((b) => b.name == name).firstOrNull ??
        Background.original;
  } on MissingPluginException {
    // Only tests have no host.
  }
}

Future<void> chooseLook(bool plain) async {
  plainLook.value = plain;
  _host.invokeMethod<void>('plain', plain).ignore();
}

ThemeData appearance(
  Brightness brightness, {
  bool plain = false,
  Background drawing = Background.original,
}) {
  final look = Look(plain, plain ? Background.original : drawing);
  final green = look.background == Background.accord;
  final dark = brightness == Brightness.dark;
  final ink = green
      ? const Color(0xff102e2b)
      : dark
      ? const Color(0xfff2f2f3)
      : const Color(0xff1b1b1d);
  final page = green
      ? const Color(0xffedf2eb)
      : switch ((plain, dark)) {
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
  final live = green
      ? const Color(0xff195749)
      : !plain
      ? ink
      : dark
      ? const Color(0xff34c065)
      : const Color(0xff1f9d4d);
  const height = Size(0, 48);
  return ThemeData(
    brightness: brightness,
    // Windows CanvasKit can only see families from the offline bundle.
    fontFamily: kIsWeb ? 'Roboto' : null,
    extensions: [look],
    scaffoldBackgroundColor: page,
    colorScheme: ColorScheme.fromSeed(
      seedColor: ink,
      brightness: brightness,
      primary: ink,
      onPrimary: green ? const Color(0xfffcfff5) : page,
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
    pageTransitionsTheme: PageTransitionsTheme(
      builders: {
        for (final platform in TargetPlatform.values) platform: const _Turn(),
      },
    ),
    dialogTheme: DialogThemeData(backgroundColor: page, shape: look.panel),
    popupMenuTheme: PopupMenuThemeData(color: surface, shape: look.control),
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

/// Pages have no background of their own: one leaves before the next arrives,
/// and the stage behind both moves its camera.
class _Turn extends PageTransitionsBuilder {
  const _Turn();

  @override
  Widget buildTransitions<T>(
    PageRoute<T> route,
    BuildContext context,
    Animation<double> animation,
    Animation<double> secondaryAnimation,
    Widget child,
  ) {
    final faded = FadeTransition(
      opacity: CurvedAnimation(
        parent: animation,
        curve: const Interval(.3, 1),
        reverseCurve: const Interval(.5, 1),
      ),
      child: FadeTransition(
        opacity: Tween(begin: 1.0, end: 0.0).animate(
          CurvedAnimation(
            parent: secondaryAnimation,
            curve: const Interval(0, .4),
          ),
        ),
        child: child,
      ),
    );
    if (MediaQuery.disableAnimationsOf(context)) return faded;
    // Keeps the swipe back from the edge of the screen.
    if (Theme.of(context).platform == TargetPlatform.iOS) {
      return const CupertinoPageTransitionsBuilder().buildTransitions(
        route,
        context,
        animation,
        secondaryAnimation,
        faded,
      );
    }
    return SlideTransition(
      position: Tween(
        begin: const Offset(.06, 0),
        end: Offset.zero,
      ).animate(CurvedAnimation(parent: animation, curve: Curves.easeOutCubic)),
      child: faded,
    );
  }
}
