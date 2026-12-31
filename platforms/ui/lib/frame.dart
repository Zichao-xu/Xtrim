// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import 'drawing.dart' show Reflection;
import 'look.dart';
import 'stage.dart';

/// The one arrangement of every page, on every device. From top to bottom:
/// where you are ([bar]), the one thing that matters now ([lead] and [note]),
/// the one step to take ([plate]), and everything else, one per line ([rows]).
///
/// The plate has the same place on every page. In a wide window the network
/// stays on the left ([side]), and the rest is on the right.
class Frame extends StatelessWidget {
  const Frame({
    super.key,
    required this.shot,
    this.scene = Scene.dashboard,
    required this.bar,
    this.tools,
    this.lead,
    this.note = '',
    this.warn = false,
    this.field,
    this.plate,
    this.rows = const [],
    this.side,
    this.heading,
  });
  final Shot shot;
  final Scene scene;

  /// The bar, and what ends it on the right.
  final Widget bar;
  final Widget? tools;
  final Widget? lead;
  final String note;

  /// The note says what went wrong.
  final bool warn;

  /// What has to be typed before the plate can be pressed.
  final Widget? field;
  final Widget? plate;
  final List<Widget> rows;
  final List<Widget>? side;

  /// Over the right part of a wide window.
  final Widget? heading;

  static const _bar = 56.0, _gap = 22.0;

  /// Rows are lit up to here; their text starts at [indent].
  static const margin = 12.0, indent = 12.0;

  /// Room for a list and a page side by side, each at least a phone wide.
  static bool wide(Size size) =>
      size.width >= 720 && size.width >= size.height && size.height >= 440;

  /// Text ends here; plates and lines run on, out over the edge.
  static double edge(BuildContext context) =>
      margin + indent + MediaQuery.paddingOf(context).right;

  @override
  Widget build(BuildContext context) {
    final current = ModalRoute.isCurrentOf(context) ?? true;
    final drawing = current && context.look.background != Background.original
        ? Stage.of(context)?.drawing
        : null;
    return Scaffold(
      backgroundColor: Colors.transparent,
      body: LayoutBuilder(
        builder: (context, box) {
          final safe = MediaQuery.paddingOf(context);
          final split = side != null;
          final left = split ? math.min(340.0, box.maxWidth * .4) : 0.0;
          // The keyboard must not move the plate.
          final height =
              box.maxHeight + MediaQuery.viewInsetsOf(context).bottom;
          final open = split
              ? (height * .4).clamp(100.0, 300.0)
              : (height * .3).clamp(110.0, 280.0);
          if (current) {
            Stage.of(context)?.aim(
              shot,
              Rect.fromLTRB(
                left,
                0,
                box.maxWidth,
                safe.top + _bar + open + _gap,
              ),
            );
          }
          if (drawing != null) {
            if (drawing.scene != scene) drawing.clear();
            drawing
              ..scene = scene
              ..barBottom = safe.top + _bar
              ..hasRows = rows.isNotEmpty;
            drawing.changed?.call();
          }
          Widget anchor(bool first, Widget child) => Builder(
            builder: (context) {
              if (drawing != null) {
                if (first) {
                  drawing.title = context;
                } else {
                  drawing.end = context;
                }
                drawing.changed?.call();
              }
              return child;
            },
          );
          Widget strip(List<Widget> children) => SizedBox(
            height: _bar,
            child: Row(children: children),
          );
          final start = split ? 28.0 : margin + safe.left;
          final page = ListView(
            padding: EdgeInsets.only(left: start, bottom: safe.bottom + 24),
            children: [
              ConstrainedBox(
                constraints: BoxConstraints(minHeight: open),
                child: Align(
                  alignment: Alignment.bottomLeft,
                  child: Padding(
                    padding: EdgeInsets.only(
                      left: indent,
                      right: edge(context),
                    ),
                    child: anchor(
                      true,
                      Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          ?lead,
                          if (note.isNotEmpty)
                            Padding(
                              padding: const EdgeInsets.only(top: 8),
                              child: ConstrainedBox(
                                constraints: const BoxConstraints(
                                  maxWidth: 520,
                                ),
                                child: Text(
                                  note,
                                  style: TextStyle(
                                    fontSize: 14,
                                    height: 1.5,
                                    color: warn
                                        ? Theme.of(context).colorScheme.error
                                        : context.muted,
                                  ),
                                ),
                              ),
                            ),
                          if (field != null)
                            Padding(
                              padding: const EdgeInsets.only(top: 12),
                              child: ConstrainedBox(
                                constraints: const BoxConstraints(
                                  maxWidth: 520,
                                ),
                                child: field,
                              ),
                            ),
                        ],
                      ),
                    ),
                  ),
                ),
              ),
              if (plate != null)
                Padding(
                  padding: const EdgeInsets.only(left: indent, top: _gap),
                  child: plate,
                ),
              anchor(
                false,
                Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [const SizedBox(height: 26), ...rows],
                ),
              ),
            ],
          );
          final body = Column(
            children: [
              SizedBox(height: safe.top),
              strip([
                SizedBox(width: start),
                Expanded(child: split ? heading ?? const SizedBox() : bar),
                ?tools,
                SizedBox(width: margin + safe.right),
              ]),
              Expanded(child: page),
            ],
          );
          if (!split) return body;
          return Row(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              SizedBox(
                width: left,
                child: ColoredBox(
                  // Keeps the dial from running through the names.
                  color: Theme.of(
                    context,
                  ).scaffoldBackgroundColor.withValues(alpha: .85),
                  child: MediaQuery.removePadding(
                    context: context,
                    removeRight: true,
                    child: Builder(
                      builder: (context) => Padding(
                        padding: EdgeInsets.only(left: margin + safe.left),
                        child: Column(
                          children: [
                            SizedBox(height: safe.top),
                            strip([Expanded(child: bar)]),
                            Expanded(
                              child: ListView(
                                padding: EdgeInsets.only(
                                  top: 16,
                                  bottom: safe.bottom + 24,
                                ),
                                children: [
                                  Column(
                                    crossAxisAlignment:
                                        CrossAxisAlignment.stretch,
                                    children: side!,
                                  ),
                                ],
                              ),
                            ),
                          ],
                        ),
                      ),
                    ),
                  ),
                ),
              ),
              Expanded(child: body),
            ],
          );
        },
      ),
    );
  }
}

/// A name with its state below, in the bar.
class Place extends StatelessWidget {
  const Place(
    this.name, {
    super.key,
    this.state = '',
    this.back = false,
    this.onBack,
  });
  final String name, state;

  /// This page was opened from another one.
  final bool back;
  final VoidCallback? onBack;

  @override
  Widget build(BuildContext context) => Row(
    children: [
      if (back)
        BackButton(onPressed: onBack)
      else
        const SizedBox(width: Frame.indent),
      Expanded(
        child: Column(
          mainAxisAlignment: MainAxisAlignment.center,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text(
              name,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: const TextStyle(fontSize: 16, fontWeight: FontWeight.w600),
            ),
            if (state.isNotEmpty)
              Text(
                state,
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: TextStyle(fontSize: 13, color: context.muted),
              ),
          ],
        ),
      ),
    ],
  );
}

/// Units and the like grow with the system's text size, but stay smaller than
/// the figures they belong to.
double _small(BuildContext context) =>
    MediaQuery.textScalerOf(context).clamp(maxScaleFactor: 1.3).scale(14);

const _heavy = TextStyle(
  fontWeight: FontWeight.w600,
  height: 1.1,
  fontFeatures: [FontFeature.tabularFigures()],
);

double _width(BuildContext context, String text, TextStyle style) {
  final painter = TextPainter(
    text: TextSpan(
      text: text,
      style: DefaultTextStyle.of(context).style.merge(style),
    ),
    textDirection: TextDirection.ltr,
    textScaler: MediaQuery.textScalerOf(context),
  )..layout();
  final width = painter.width;
  painter.dispose();
  return width;
}

Widget _figure(
  BuildContext context,
  double size,
  String text, {
  String label = '',
  String unit = '',
  int lines = 1,
}) => Column(
  crossAxisAlignment: CrossAxisAlignment.start,
  mainAxisSize: MainAxisSize.min,
  children: [
    if (label.isNotEmpty)
      Text(label, style: TextStyle(fontSize: 14, color: context.muted)),
    Text.rich(
      TextSpan(
        text: text,
        style: _heavy.copyWith(fontSize: size, letterSpacing: size * -.03),
        children: [
          if (unit.isNotEmpty)
            TextSpan(
              text: ' $unit',
              style: TextStyle(
                fontSize: _small(context),
                fontWeight: FontWeight.w400,
                letterSpacing: 0,
                color: context.muted,
              ),
            ),
        ],
      ),
      // Sized to the page already.
      textScaler: TextScaler.noScaling,
      maxLines: lines,
      overflow: TextOverflow.ellipsis,
    ),
  ],
);

/// The one thing that matters on a page, as large as the page allows.
class Lead extends StatelessWidget {
  const Lead(this.text, {super.key, this.label = '', this.unit = ''});
  final String text, label, unit;

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final wide = MediaQuery.textScalerOf(context).scale(100);
      final em = _width(context, text, _heavy.copyWith(fontSize: 100)) / wide;
      // On a short screen it must not push the plate down.
      final largest = unit.isEmpty
          ? 56.0
          : math.min(104.0, MediaQuery.sizeOf(context).height * .19);
      final figure = _figure(
        context,
        (box.maxWidth / em).clamp(28.0, largest),
        text,
        label: label,
        unit: unit,
        lines: 2,
      );
      final light = Stage.of(context)?.drawing.light;
      if (light == null ||
          context.look.background != Background.accord ||
          !TickerMode.valuesOf(context).enabled) {
        return figure;
      }
      return RepaintBoundary(
        child: ValueListenableBuilder(
          valueListenable: light,
          child: figure,
          builder: (context, p, child) => ShaderMask(
            shaderCallback: (r) => Reflection.heading(p, r),
            blendMode: BlendMode.srcIn,
            child: child,
          ),
        ),
      );
    },
  );
}

/// What arrives and leaves this device right now, in KB/s. The blades behind
/// show the same two.
class Rates extends StatelessWidget {
  const Rates(this.labels, {super.key, required this.down, required this.up});
  final (String, String) labels;
  final double? down, up;

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final small = _small(context);
      final unit =
          _width(context, ' KB/s', const TextStyle(fontSize: 100)) /
              MediaQuery.textScalerOf(context).scale(100) *
              small +
          4;
      final em =
          _width(context, '999.9', _heavy.copyWith(fontSize: 100)) /
          MediaQuery.textScalerOf(context).scale(100);
      // The second is half the size of the first; the widest numbers fit, so
      // nothing moves when they change.
      final size = ((box.maxWidth - 2 * unit - 24) / (em * 1.5)).clamp(
        0.0,
        88.0,
      );
      final beside = size >= small * 2.6;
      final first = beside
          ? size
          : ((box.maxWidth - unit) / em).clamp(24.0, 64.0);
      Widget reading(String label, double? rate, double size) {
        final big = rate != null && rate >= 1000;
        return _figure(
          context,
          size,
          rate == null ? '—' : (big ? rate / 1000 : rate).toStringAsFixed(1),
          label: label,
          unit: big ? 'MB/s' : 'KB/s',
        );
      }

      final readings = [
        reading(labels.$1, down, first),
        reading(labels.$2, up, first / 2),
      ];
      if (!beside) {
        return Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [readings.first, const SizedBox(height: 8), readings.last],
        );
      }
      return Row(
        crossAxisAlignment: CrossAxisAlignment.end,
        children: [
          SizedBox(width: em * first + unit + 24, child: readings.first),
          Flexible(child: readings.last),
        ],
      );
    },
  );
}

/// The one step to take: the only surface on a page. It starts at the text
/// and runs off the page on the right, like the blades. Quiet while pressing
/// it only undoes something, or does nothing.
class Plate extends StatelessWidget {
  const Plate(
    this.text, {
    super.key,
    this.value = '',
    this.icon = Icons.arrow_forward_rounded,
    this.busy = false,
    this.quiet = false,
    this.autofocus = false,
    this.focusNode,
    required this.onTap,
  });
  final String text, value;
  final IconData icon;
  final bool busy, quiet, autofocus;
  final FocusNode? focusNode;
  final VoidCallback? onTap;

  @override
  Widget build(BuildContext context) {
    final plain = context.look.plain;
    final edge = Frame.edge(context);
    final drawing = Stage.of(context)?.drawing;
    final style = ButtonStyle(
      backgroundBuilder:
          quiet ||
              busy ||
              onTap == null ||
              drawing == null ||
              context.look.background == Background.original ||
              !TickerMode.valuesOf(context).enabled
          ? null
          : (ctx, states, child) => RepaintBoundary(
              child: CustomPaint(
                painter: Reflection(
                  drawing.light,
                  context.look.background == Background.accord,
                  Theme.of(context).brightness == Brightness.dark,
                ),
                child: child,
              ),
            ),
      minimumSize: const WidgetStatePropertyAll(Size(double.infinity, 60)),
      padding: WidgetStatePropertyAll(
        EdgeInsets.fromLTRB(18, 10, plain ? 18 : edge, 10),
      ),
      textStyle: WidgetStatePropertyAll(
        DefaultTextStyle.of(
          context,
        ).style.copyWith(fontSize: 17, fontWeight: FontWeight.w600),
      ),
      shape: WidgetStatePropertyAll(
        plain
            ? context.look.control
            : const BeveledRectangleBorder(
                borderRadius: BorderRadius.only(
                  bottomLeft: Radius.circular(16),
                ),
              ),
      ),
    );
    final child = Builder(
      builder: (context) {
        final ink = DefaultTextStyle.of(context).style.color!;
        return Row(
          children: [
            if (value.isEmpty)
              Expanded(child: Text(text))
            else ...[
              Text(text),
              const SizedBox(width: 16),
              Expanded(
                child: Text(
                  value,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  textAlign: TextAlign.end,
                  style: TextStyle(
                    fontSize: 15,
                    fontWeight: FontWeight.w400,
                    color: ink.withValues(alpha: ink.a * .7),
                  ),
                ),
              ),
            ],
            const SizedBox(width: 10),
            busy
                ? const SizedBox.square(
                    dimension: 18,
                    child: CircularProgressIndicator(strokeWidth: 2),
                  )
                : Icon(icon, size: 20),
          ],
        );
      },
    );
    final press = busy ? null : onTap;
    return Padding(
      padding: EdgeInsets.only(right: plain ? edge : 0),
      // One kind of button, so it keeps the focus when it turns quiet.
      child: FilledButton(
        clipBehavior: style.backgroundBuilder == null
            ? Clip.none
            : Clip.antiAlias,
        // Pages that share the node share the button: a new one would not
        // know that it already has the focus, and would stay dark.
        key: focusNode == null ? null : GlobalObjectKey(focusNode!),
        style: style.merge(
          quiet
              ? Theme.of(context).outlinedButtonTheme.style
              : Theme.of(context).filledButtonTheme.style,
        ),
        autofocus: autofocus,
        focusNode: focusNode,
        onPressed: press,
        child: child,
      ),
    );
  }
}

/// Over a few [Line]s.
class Heading extends StatelessWidget {
  const Heading(this.text, {super.key, this.value = ''});
  final String text, value;

  @override
  Widget build(BuildContext context) => Padding(
    padding: EdgeInsets.fromLTRB(Frame.indent, 0, Frame.edge(context), 10),
    child: DefaultTextStyle.merge(
      style: TextStyle(fontSize: 14, color: context.muted),
      child: Row(
        children: [
          Expanded(child: Text(text)),
          Text(value),
        ],
      ),
    ),
  );
}

/// Everything else on a page. A thin rule above it runs off the page.
class Line extends StatelessWidget {
  const Line(
    this.title, {
    super.key,
    this.text = '',
    this.value = '',
    this.mark,
    this.icon,
    this.end,
    this.on = true,
    this.chosen = false,
    this.danger = false,
    this.autofocus = false,
    this.onTap,
    this.onMenu,
  });
  final String title, text, value;

  /// Whether the device is online.
  final bool? mark;
  final IconData? icon;
  final Widget? end;

  /// Out of reach right now when false.
  final bool on;
  final bool chosen, danger, autofocus;
  final VoidCallback? onTap;
  final ValueChanged<Offset>? onMenu;

  @override
  Widget build(BuildContext context) => InkWell(
    autofocus: autofocus,
    onTap: on ? onTap : null,
    onSecondaryTapUp: onMenu == null ? null : (e) => onMenu!(e.globalPosition),
    child: Builder(
      builder: (context) {
        // The remote's cursor must be seen from across the room.
        final here =
            onTap != null &&
            Focus.of(context).hasFocus &&
            FocusManager.instance.highlightMode ==
                FocusHighlightMode.traditional;
        final page = Theme.of(context).scaffoldBackgroundColor;
        final muted = here ? page : context.muted;
        final ink = here
            ? page
            : danger
            ? Theme.of(context).colorScheme.error
            : on
            ? context.ink
            : muted;
        return DecoratedBox(
          decoration: BoxDecoration(
            color: here
                ? context.ink
                : chosen
                ? context.ink.withValues(alpha: .1)
                : null,
          ),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              const Divider(height: 1, indent: Frame.indent),
              ConstrainedBox(
                constraints: const BoxConstraints(minHeight: 60),
                child: Padding(
                  padding: EdgeInsets.fromLTRB(
                    Frame.indent,
                    10,
                    Frame.edge(context),
                    10,
                  ),
                  child: Row(
                    children: [
                      if (mark != null) ...[
                        Mark(mark!, color: here ? page : null),
                        const SizedBox(width: 14),
                      ],
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text(
                              title,
                              maxLines: 2,
                              overflow: TextOverflow.ellipsis,
                              style: TextStyle(
                                fontSize: 16,
                                fontWeight: FontWeight.w600,
                                color: ink,
                              ),
                            ),
                            if (text.isNotEmpty)
                              Padding(
                                padding: const EdgeInsets.only(top: 2),
                                child: Text(
                                  text,
                                  style: TextStyle(
                                    fontSize: 13,
                                    height: 1.45,
                                    color: muted,
                                    fontFeatures: const [
                                      FontFeature.tabularFigures(),
                                    ],
                                  ),
                                ),
                              ),
                          ],
                        ),
                      ),
                      if (value.isNotEmpty) ...[
                        const SizedBox(width: 12),
                        Text(
                          value,
                          style: TextStyle(
                            fontSize: 14,
                            color: muted,
                            fontFeatures: const [FontFeature.tabularFigures()],
                          ),
                        ),
                      ],
                      if (icon != null) ...[
                        const SizedBox(width: 12),
                        Icon(icon, size: 18, color: muted),
                      ],
                      if (end != null) ...[const SizedBox(width: 12), end!],
                    ],
                  ),
                ),
              ),
            ],
          ),
        );
      },
    ),
  );
}

/// A [Line] with a switch at its end.
class Choice extends StatelessWidget {
  const Choice(
    this.title, {
    super.key,
    this.text = '',
    required this.value,
    this.autofocus = false,
    required this.onChanged,
  });
  final String title, text;
  final bool value, autofocus;
  final ValueChanged<bool>? onChanged;

  @override
  Widget build(BuildContext context) => MergeSemantics(
    child: Line(
      title,
      text: text,
      autofocus: autofocus,
      on: onChanged != null,
      onTap: () => onChanged!(!value),
      end: ExcludeFocus(
        child: Switch.adaptive(
          value: value,
          activeTrackColor: context.live,
          activeThumbColor: context.thumb,
          onChanged: onChanged,
        ),
      ),
    ),
  );
}

/// One set of local appearance choices across all control apps.
List<Widget> appearanceRows(
  BuildContext context,
  void Function(WidgetBuilder) open,
) {
  final zh = Localizations.localeOf(context).languageCode == 'zh';
  String title(Background b) => zh
      ? b.label
      : switch (b) {
          Background.original => 'Original',
          Background.register => 'Foldback',
          Background.accord => 'Wind and Interface',
        };
  final label = zh ? '背景' : 'Background';
  return [
    LookChoice(zh ? '简洁外观' : 'Plain look'),
    if (!context.look.plain)
      Line(
        label,
        value: title(context.look.background),
        icon: Icons.arrow_forward_rounded,
        onTap: () => open(
          (page) => Frame(
            shot: Shot.far,
            scene: Scene.settings,
            bar: Place(zh ? '设置' : 'Settings', back: true),
            lead: Lead(label),
            rows: [
              for (final choice in Background.values)
                Line(
                  title(choice),
                  autofocus: choice == page.look.background,
                  icon: choice == page.look.background
                      ? Icons.check_rounded
                      : null,
                  onTap: () {
                    chooseBackground(choice);
                    Navigator.pop(page);
                  },
                ),
            ],
          ),
        ),
      ),
  ];
}

/// Chooses the look, in the settings of every app.
class LookChoice extends StatelessWidget {
  const LookChoice(this.label, {super.key});
  final String label;

  @override
  Widget build(BuildContext context) => ValueListenableBuilder(
    valueListenable: plainLook,
    builder: (context, plain, _) =>
        Choice(label, value: plain, onChanged: chooseLook),
  );
}

/// The build identifies the app release independently of any installed service.
class SourceLink extends StatelessWidget {
  const SourceLink({super.key, this.translate});
  final String Function(String, String)? translate;

  static const release = String.fromEnvironment('XTRIM_RELEASE');
  static const _path = release == '' ? 'latest/download' : 'download/v$release';
  static const url =
      'https://github.com/Zichao-xu/Xtrim/releases/$_path/Xtrim-Source.tar.gz';

  @override
  Widget build(BuildContext context) {
    String t(String zh, String en) => translate?.call(zh, en) ?? zh;
    final name = release.isEmpty ? 'Xtrim' : 'Xtrim v$release';
    final terms = t(
      '通过网络提供修改版时，须向远程交互用户免费提供对应源码。',
      'If you run a modified version over a network, offer its corresponding source to remote users at no charge.',
    );
    final other = t(
      '其他版本请在 GitHub 发布页选择对应版本。',
      'For other versions, select the matching release on GitHub.',
    );
    return Line(
      t('复制源码下载链接', 'Copy source download link'),
      text: [
        '$name · AGPL-3.0-only',
        terms,
        if (release.isEmpty) other,
        url,
      ].join('\n'),
      icon: Icons.copy_rounded,
      onTap: () async {
        await Clipboard.setData(const ClipboardData(text: url));
        if (!context.mounted) return;
        ScaffoldMessenger.of(context)
          ..hideCurrentSnackBar()
          ..showSnackBar(
            SnackBar(content: Text(t('已复制源码链接', 'Source link copied'))),
          );
      },
    );
  }
}
