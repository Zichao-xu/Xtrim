import 'package:flutter/material.dart';

/// The look shared by the phone, tablet, TV and Mac apps: plain surfaces, one
/// shape, and one colour, which only ever means "working".
const rounded = RoundedRectangleBorder(
  borderRadius: BorderRadius.all(Radius.circular(10)),
);

ThemeData appearance(Brightness brightness) {
  final dark = brightness == Brightness.dark;
  final ink = dark ? const Color(0xfff2f2f3) : const Color(0xff1b1b1d);
  final page = dark ? const Color(0xff18181a) : const Color(0xfff5f5f7);
  final surface = dark ? const Color(0xff242427) : Colors.white;
  final live = dark ? const Color(0xff34c065) : const Color(0xff1f9d4d);
  const height = Size(0, 48);
  return ThemeData(
    brightness: brightness,
    scaffoldBackgroundColor: page,
    colorScheme: ColorScheme.fromSeed(
      seedColor: ink,
      brightness: brightness,
      primary: ink,
      onPrimary: page,
      secondary: live,
      surface: surface,
      onSurface: ink,
      onSurfaceVariant: ink.withValues(alpha: .62),
      surfaceTint: Colors.transparent,
    ),
    dividerTheme: DividerThemeData(
      color: ink.withValues(alpha: .09),
      space: 1,
      thickness: 1,
    ),
    appBarTheme: AppBarTheme(backgroundColor: page, scrolledUnderElevation: 0),
    dialogTheme: DialogThemeData(backgroundColor: page, shape: rounded),
    bottomSheetTheme: BottomSheetThemeData(backgroundColor: page),
    popupMenuTheme: PopupMenuThemeData(color: surface, shape: rounded),
    listTileTheme: ListTileThemeData(
      contentPadding: const EdgeInsets.symmetric(horizontal: 16),
      iconColor: ink.withValues(alpha: .62),
    ),
    filledButtonTheme: FilledButtonThemeData(
      style: FilledButton.styleFrom(shape: rounded, minimumSize: height),
    ),
    outlinedButtonTheme: OutlinedButtonThemeData(
      style: OutlinedButton.styleFrom(
        shape: rounded,
        minimumSize: height,
        foregroundColor: ink,
        side: BorderSide(color: ink.withValues(alpha: .2)),
      ),
    ),
    textButtonTheme: TextButtonThemeData(
      style: TextButton.styleFrom(shape: rounded),
    ),
  );
}

extension Tones on BuildContext {
  Color get ink => Theme.of(this).colorScheme.onSurface;
  Color get muted => Theme.of(this).colorScheme.onSurfaceVariant;
  Color get live => Theme.of(this).colorScheme.secondary;
}

/// Filled and green while something works, an outline when it does not.
class Dot extends StatelessWidget {
  const Dot(this.on, {super.key});
  final bool on;

  @override
  Widget build(BuildContext context) => Container(
    width: 8,
    height: 8,
    decoration: BoxDecoration(
      shape: BoxShape.circle,
      color: on ? context.live : null,
      border: on ? null : Border.all(color: context.muted, width: 1.5),
    ),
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
    shape: rounded,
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
        Text(
          value,
          style: const TextStyle(fontFeatures: [FontFeature.tabularFigures()]),
        ),
      ],
    ),
  );
}

/// The only thing on the page while there is nothing to show yet: what is
/// going on, and what to do about it.
class Moment extends StatelessWidget {
  const Moment({
    super.key,
    this.icon = const Icon(Icons.power_settings_new_rounded),
    required this.title,
    this.text = '',
    this.children = const [],
  });
  final Widget icon;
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
              child: IconTheme.merge(
                data: IconThemeData(size: 40, color: context.muted),
                child: icon,
              ),
            ),
            const SizedBox(height: 16),
            Text(
              title,
              textAlign: TextAlign.center,
              style: const TextStyle(fontSize: 20, fontWeight: FontWeight.w600),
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
