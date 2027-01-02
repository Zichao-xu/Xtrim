// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:math' as math;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import 'connection.dart';
import 'frame.dart' show Frame;
import 'look.dart';

/// Read-only snapshot from the selected exit. Only the core keeps time,
/// decides what counts as a break and grades it.
class ExitScore {
  const ExitScore._(this._map, this.name, this.id, this.state);
  final Map _map;
  final String name, id, state;

  static ExitScore? read(
    Object? raw, {
    required String name,
    required String id,
    required MemberConnection? connection,
    required String? internet,
  }) {
    if (id.isEmpty ||
        raw is! Map ||
        raw['schema'] != 3 ||
        raw['observation'] is! String ||
        raw['timeline'] is! String ||
        raw['recent'] is! String ||
        raw['unproven'] is! bool ||
        raw['persisted'] is! bool) {
      return null;
    }
    for (final key in ['score', 'hourScore', 'dayScore', 'weekScore']) {
      final value = raw[key];
      if (!raw.containsKey(key) ||
          value != null &&
              (value is! num || !value.isFinite || value < 0 || value > 100)) {
        return null;
      }
    }
    // A stale internet verdict must never override loss of the local link.
    final state = switch (connection) {
      MemberConnection.noUplink => 'no-uplink',
      MemberConnection.searching => 'searching',
      MemberConnection.unknown => 'unknown',
      _ =>
        raw['observation'] == internet
            ? raw['observation'] as String
            : 'unknown',
    };
    return ExitScore._(raw, name, id, state);
  }

  num? number(String key) => switch (_map[key]) {
    num n when n.isFinite && n >= 0 => n,
    _ => null,
  };
  String value(String key) => number(key)?.toStringAsFixed(2) ?? '—';
  String count(String key) => number(key)?.toStringAsFixed(0) ?? '—';
  bool get unproven => _map['unproven'] == true;
  num get breaks => (number('dayOutages') ?? 0) + (number('dayLosses') ?? 0);
  String get strip => _map['timeline'] as String;
}

class ExitScoreOverlay extends StatefulWidget {
  const ExitScoreOverlay({
    super.key,
    required this.child,
    required this.score,
    this.tv = false,
    this.onBack,
  });
  final Widget child;
  final ExitScore? score;
  final bool tv;
  final VoidCallback? onBack;

  @override
  State<ExitScoreOverlay> createState() => _OverlayState();
}

class _OverlayState extends State<ExitScoreOverlay> {
  Offset? position;
  bool expanded = false;
  final scroll = ScrollController();
  final badge = FocusNode();

  @override
  void didUpdateWidget(ExitScoreOverlay oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (oldWidget.score?.id != widget.score?.id) expanded = false;
  }

  @override
  void dispose() {
    scroll.dispose();
    badge.dispose();
    super.dispose();
  }

  void close() {
    setState(() => expanded = false);
    if (widget.tv) badge.requestFocus();
  }

  void move(double direction) {
    if (!scroll.hasClients) return;
    final p = scroll.position;
    scroll.jumpTo(
      (p.pixels + direction * p.viewportDimension * .65).clamp(
        0,
        p.maxScrollExtent,
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final s = widget.score;
    final report = s == null ? null : _Report(context, s);
    return PopScope(
      canPop: !expanded && widget.onBack == null,
      onPopInvokedWithResult: (popped, _) {
        if (!popped) (expanded ? close : widget.onBack)?.call();
      },
      child: Stack(
        fit: StackFit.expand,
        children: [
          ExcludeFocus(excluding: expanded, child: widget.child),
          if (report != null && !expanded)
            SafeArea(
              minimum: const EdgeInsets.fromLTRB(12, 0, 12, 12),
              child: LayoutBuilder(
                builder: (context, box) {
                  // A short phone has only a small gap above the transfer rates.
                  final compact =
                      box.maxHeight < 650 &&
                      !Frame.wide(MediaQuery.sizeOf(context));
                  final height = compact ? 50.0 : 64.0;
                  final width = math.min(200.0, box.maxWidth);
                  final x = box.maxWidth - width;
                  final y = math.max(0.0, box.maxHeight - height);
                  Offset clamp(Offset point) =>
                      Offset(point.dx.clamp(0, x), point.dy.clamp(0, y));
                  final point = clamp(position ?? Offset(x, 56));
                  return Stack(
                    children: [
                      Positioned(
                        left: point.dx,
                        top: point.dy,
                        width: width,
                        height: height,
                        child: GestureDetector(
                          onPanUpdate: (e) => setState(
                            () =>
                                position = clamp((position ?? point) + e.delta),
                          ),
                          child: Material(
                            elevation: 4,
                            shadowColor: Colors.black45,
                            color: context.ink,
                            shape: context.look.control,
                            clipBehavior: Clip.antiAlias,
                            child: InkWell(
                              key: const ValueKey('exit-score-badge'),
                              focusNode: badge,
                              focusColor: Theme.of(context).colorScheme.error,
                              onTap: () => setState(() => expanded = true),
                              child: report.badge(compact),
                            ),
                          ),
                        ),
                      ),
                    ],
                  );
                },
              ),
            ),
          if (report != null && expanded) ...[
            ModalBarrier(
              color: Colors.black38,
              onDismiss: close,
              semanticsLabel: MaterialLocalizations.of(
                context,
              ).closeButtonTooltip,
            ),
            SafeArea(
              minimum: const EdgeInsets.all(10),
              child: Align(
                alignment: Alignment.topRight,
                child: ConstrainedBox(
                  constraints: const BoxConstraints(
                    maxWidth: 430,
                    maxHeight: 780,
                  ),
                  child: CallbackShortcuts(
                    bindings: {
                      const SingleActivator(LogicalKeyboardKey.escape): close,
                      const SingleActivator(LogicalKeyboardKey.arrowDown): () =>
                          move(1),
                      const SingleActivator(LogicalKeyboardKey.arrowUp): () =>
                          move(-1),
                    },
                    child: Material(
                      key: const ValueKey('exit-score-details'),
                      color: Theme.of(context).colorScheme.surface,
                      shape: context.look.panel,
                      clipBehavior: Clip.antiAlias,
                      child: report.details(scroll, close),
                    ),
                  ),
                ),
              ),
            ),
          ],
        ],
      ),
    );
  }
}

String _duration(num? ms) {
  if (ms == null) return '—';
  if (ms > 300000) {
    final d = Duration(milliseconds: ms.round());
    String pad(int x) => (x % 60).toString().padLeft(2, '0');
    return '${d.inHours}:${pad(d.inMinutes)}:${pad(d.inSeconds)}';
  }
  return '${(ms / 1000).toStringAsFixed(ms % 1000 == 0 ? 0 : 1)} s';
}

String _date(int? seconds) {
  if (seconds == null || seconds <= 0 || seconds > 8640000000000) return '—';
  return DateTime.fromMillisecondsSinceEpoch(
    seconds * 1000,
  ).toString().substring(5, 19);
}

class _Report {
  _Report(this.context, this.s);
  final BuildContext context;
  final ExitScore s;
  late final zh = Localizations.localeOf(context).languageCode == 'zh';
  String t(String cn, String en) => zh ? cn : en;
  String time(String key) => _duration(s.number(key));
  String count(String key) => t('${s.count(key)} 次', s.count(key));

  late final danger = Theme.of(context).colorScheme.error;
  late final status = switch (s.state) {
    'offline' => t('出口断网', 'Exit offline'),
    'online' when s.unproven => t('刚恢复', 'Just back'),
    'online' => t('上网正常', 'Online'),
    'no-uplink' => t('本机没网', 'No local link'),
    'searching' => t('未连上出口', 'Unreachable'),
    'checking' => t('检测中', 'Checking'),
    _ => t('待判定', 'Unconfirmed'),
  };
  late final insufficient = s.number('score') == null;
  late final noGrade = t('数据不足', 'Insufficient data');
  late final failing = s.state == 'offline' || s.state == 'searching';
  late final stateTime = s.state == s._map['observation']
      ? time('stateMs')
      : '—';

  /// What is wrong now and on whose side, as far as this device can tell.
  String? get verdict => switch (s.state) {
    'offline' => t(
      '能连上出口设备，但它自己上不了网。断开期间最高 59 分。',
      'The exit device answers but has no internet access. A broken exit scores 59 at most.',
    ),
    'searching' => t(
      '连不上出口设备。从本机还分不清是它离线，还是中间线路不通。断开期间最高 59 分。',
      'The exit device does not answer. This device cannot tell whether it is off or the path is blocked. A broken exit scores 59 at most.',
    ),
    'no-uplink' => t(
      '本机没网，问题不在出口，这段时间不计分。',
      'This device has no network. The exit is not at fault and nothing is scored.',
    ),
    'online' when s.unproven => t(
      '出口刚恢复。连续稳定 5 分钟才算恢复，在此之前最高 59 分。',
      'The exit is back. It scores 59 at most until it has held for 5 minutes.',
    ),
    'online' => null,
    _ => t(
      '暂时无法确认出口能否上网，这段时间不计分。',
      'Internet access through the exit is unconfirmed. Nothing is scored.',
    ),
  };

  TextStyle style(
    double size, {
    Color? color,
    FontWeight weight = FontWeight.w500,
  }) => TextStyle(
    fontSize: size,
    height: 1.25,
    color: color ?? context.ink,
    fontWeight: weight,
    fontFeatures: const [FontFeature.tabularFigures()],
  );

  Widget strip(Color ink, Color alert, double height) => SizedBox(
    width: double.infinity,
    height: height,
    child: CustomPaint(painter: _Strip(s.strip, ink, alert)),
  );

  Widget badge(bool compact) {
    final ink = Theme.of(context).colorScheme.onPrimary;
    final alert = Color.lerp(danger, ink, .28)!;
    final label = t('近 24 小时', 'Last 24 h');
    Widget fit(Widget child, {bool end = false}) => Expanded(
      child: FittedBox(
        fit: BoxFit.scaleDown,
        alignment: end ? Alignment.centerRight : Alignment.centerLeft,
        child: child,
      ),
    );
    return Padding(
      padding: EdgeInsets.symmetric(horizontal: 11, vertical: compact ? 5 : 8),
      child: Column(
        children: [
          Expanded(
            child: Row(
              children: [
                fit(
                  Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(label, style: style(12, color: ink)),
                      Row(
                        children: [
                          Text(
                            s.value('score'),
                            style: style(
                              insufficient ? 15 : 23,
                              color: ink,
                              weight: FontWeight.w700,
                            ),
                          ),
                          if (insufficient) ...[
                            const SizedBox(width: 4),
                            Text(
                              noGrade,
                              style: style(
                                13,
                                color: ink,
                                weight: FontWeight.w700,
                              ),
                            ),
                          ],
                        ],
                      ),
                    ],
                  ),
                ),
                const SizedBox(width: 4),
                fit(
                  Column(
                    crossAxisAlignment: CrossAxisAlignment.end,
                    children: [
                      Text(
                        '$status  ›',
                        style: style(
                          14,
                          color: failing ? alert : ink,
                          weight: FontWeight.w700,
                        ),
                      ),
                      Text(
                        t(
                          '断开 ${s.breaks} 次',
                          s.breaks == 1 ? '1 break' : '${s.breaks} breaks',
                        ),
                        style: style(13, color: ink),
                      ),
                    ],
                  ),
                  end: true,
                ),
              ],
            ),
          ),
          const SizedBox(height: 4),
          strip(ink, alert, compact ? 6 : 9),
        ],
      ),
    );
  }

  /// One measure over the three spans, on the same line.
  Widget spans(
    String label,
    String Function(String span) value, {
    bool strong = false,
    bool Function(String span)? alert,
  }) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 5),
    child: Row(
      children: [
        Expanded(
          flex: 4,
          child: Text(label, style: style(13, color: context.muted)),
        ),
        for (final span in ['hour', 'day', 'week']) ...[
          const SizedBox(width: 6),
          Expanded(
            flex: 3,
            child: FittedBox(
              fit: BoxFit.scaleDown,
              alignment: Alignment.centerRight,
              child: Text(
                value(span),
                style: style(
                  strong ? 17 : 13,
                  color: alert?.call(span) == true ? danger : null,
                  weight: strong ? FontWeight.w700 : FontWeight.w500,
                ),
              ),
            ),
          ),
        ],
      ],
    ),
  );

  Widget section(String text) => Padding(
    padding: const EdgeInsets.only(top: 16, bottom: 6),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        const Divider(),
        const SizedBox(height: 12),
        Text(text, style: style(15, weight: FontWeight.w700)),
      ],
    ),
  );

  Widget note(String text) => Padding(
    padding: const EdgeInsets.only(top: 4),
    child: Text(
      text,
      style: style(12, color: context.muted).copyWith(height: 1.5),
    ),
  );

  Iterable<Widget> current() sync* {
    yield Row(
      children: [
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(
                t('近 24 小时评分', 'Score, last 24 h'),
                style: style(13, color: context.muted),
              ),
              FittedBox(
                fit: BoxFit.scaleDown,
                child: Text(
                  insufficient ? noGrade : s.value('score'),
                  style: style(
                    insufficient ? 25 : 40,
                    color: failing ? danger : null,
                    weight: FontWeight.w700,
                  ),
                ),
              ),
            ],
          ),
        ),
        const SizedBox(width: 8),
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.end,
            children: [
              Text(
                t('当前状态持续', 'Time in this state'),
                textAlign: TextAlign.right,
                style: style(13, color: context.muted),
              ),
              Text(
                stateTime,
                textAlign: TextAlign.right,
                style: style(18, weight: FontWeight.w700),
              ),
            ],
          ),
        ),
      ],
    );
    if (verdict case final text?) yield note(text);
    if (insufficient) {
      yield note(
        t(
          '计分满 5 分钟后给分，断开的出口满 1 分钟就给分。',
          'A score needs 5 minutes of evidence, or 1 minute if the exit is broken.',
        ),
      );
    }
    if (s._map['persisted'] != true) {
      yield note(
        t(
          '记录未保存，重启后可能丢失。',
          'History could not be saved. It may be lost on restart.',
        ),
      );
    }
  }

  Iterable<Widget> spanTable() sync* {
    yield section(t('最近 1 小时', 'Last hour'));
    yield strip(context.live, danger, 24);
    yield note(
      t(
        '每格 1 分钟。高柱正常，红色高柱断网，红色矮柱未连上，灰色低柱未计分。',
        'One bar per minute. High bars online, tall red offline, short red unreachable, low gray unscored.',
      ),
    );
    yield section(t('稳定性', 'Stability'));
    yield spans(
      '',
      (span) => switch (span) {
        'hour' => t('近 1 小时', '1 hour'),
        'day' => t('近 24 小时', '24 hours'),
        _ => t('近 7 天', '7 days'),
      },
    );
    yield spans(
      t('评分', 'Score'),
      (span) => s.value('${span}Score'),
      strong: true,
      alert: (span) => (s.number('${span}Score') ?? 100) < 60,
    );
    for (final (label, key) in [
      (t('出口断网', 'Exit offline'), 'Outages'),
      (t('未连上出口', 'Unreachable'), 'Losses'),
    ]) {
      yield spans(
        label,
        (span) => count('$span$key'),
        alert: (span) => (s.number('$span$key') ?? 0) > 0,
      );
    }
    for (final (label, key) in [
      (t('正常时长', 'Online time'), 'OnlineMs'),
      (t('断网时长', 'Offline time'), 'OfflineMs'),
      (t('未连上时长', 'Unreachable time'), 'LostMs'),
      (t('本机没网', 'No local link'), 'LocalMs'),
      (t('未判定', 'Unconfirmed'), 'OtherMs'),
    ]) {
      yield spans(label, (span) => time('$span$key'));
    }
    yield note(
      t(
        '断过的那一段整段作废。近 1 小时按 5 分钟一段，近 24 小时和近 7 天按 1 小时一段。评分是没断过的正常时长占计分时长的比例，本机没网和未判定不计分。',
        'A stretch in which the exit broke counts for nothing: five minutes in the last hour, a whole hour in the last day and week. The score is the unbroken online share of scored time. Unconfirmed time and time without a local link are not scored.',
      ),
    );
  }

  Iterable<Widget> history() sync* {
    final recent = s._map['recent'] as String;
    if (recent.isEmpty) return;
    yield section(t('最近的断开', 'Recent breaks'));
    for (final entry in recent.split('|')) {
      final parts = entry.split(',').map(int.tryParse).toList();
      if (parts.length != 5 || parts.contains(null)) continue;
      final [at, ms, state, cause, relay] = parts.cast<int>();
      final result = switch (state) {
        1 => t('尚未恢复', 'Not back yet'),
        2 => t('本机重连前未恢复', 'Not back before reconnecting'),
        3 => t('已恢复', 'Recovered'),
        _ => null,
      };
      if (result == null) continue;
      final what = [
        if (cause & 1 != 0) t('出口断网', 'Exit offline'),
        if (cause & 2 != 0) t('未连上出口', 'Unreachable'),
      ].join(t('、', ', '));
      final path = relay == 1 ? t('中继', 'Relay') : t('直连', 'Direct');
      // Without observation throughout, the exit may have come back earlier.
      final span = cause & 4 != 0
          ? t('最长 ${_duration(ms)}', 'up to ${_duration(ms)}')
          : _duration(ms);
      yield Padding(
        padding: const EdgeInsets.symmetric(vertical: 5),
        child: Row(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Expanded(
              child: Text(_date(at), style: style(13, color: context.muted)),
            ),
            const SizedBox(width: 7),
            Expanded(
              flex: 2,
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.end,
                children: [
                  Text(
                    '$what · $span',
                    textAlign: TextAlign.right,
                    style: style(14, weight: FontWeight.w600),
                  ),
                  Text(
                    '$path · $result',
                    textAlign: TextAlign.right,
                    style: style(
                      12,
                      color: state == 1 ? danger : context.muted,
                    ),
                  ),
                ],
              ),
            ),
          ],
        ),
      );
    }
  }

  Widget details(ScrollController scroll, VoidCallback close) => Column(
    children: [
      Padding(
        padding: const EdgeInsets.fromLTRB(18, 5, 6, 3),
        child: Row(
          children: [
            Mark(
              failing || s.state == 'online',
              color: failing ? danger : null,
            ),
            const SizedBox(width: 8),
            Expanded(
              child: Text(
                s.name,
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: style(16, weight: FontWeight.w700),
              ),
            ),
            const SizedBox(width: 8),
            Expanded(
              child: Text(
                status,
                textAlign: TextAlign.end,
                style: style(13, color: failing ? danger : context.muted),
              ),
            ),
            IconButton(
              autofocus: true,
              onPressed: close,
              icon: const Icon(Icons.close, size: 20),
              tooltip: MaterialLocalizations.of(context).closeButtonTooltip,
            ),
          ],
        ),
      ),
      const Divider(),
      Expanded(
        child: Scrollbar(
          controller: scroll,
          child: ListView(
            controller: scroll,
            padding: const EdgeInsets.fromLTRB(18, 12, 18, 22),
            children: [...current(), ...spanTable(), ...history()],
          ),
        ),
      ),
    ],
  );
}

class _Strip extends CustomPainter {
  const _Strip(this.history, this.ink, this.alert);
  final String history;
  final Color ink, alert;

  @override
  void paint(Canvas canvas, Size size) {
    final dx = size.width / 60;
    final paint = Paint()..strokeWidth = dx * .69;
    for (int i = 0; i < 60; i++) {
      final index = history.length - 60 + i;
      final state = index < 0 ? '' : history[index];
      final x = dx * (i + .5);
      final h = switch (state) {
        '+' => 1.0,
        '-' => .8,
        'P' => .5,
        '' => .08,
        _ => .22,
      };
      paint.color = switch (state) {
        '+' => ink,
        '-' || 'P' => alert,
        _ => ink.withValues(alpha: .36),
      };
      canvas.drawLine(
        Offset(x, size.height),
        Offset(x, size.height * (1 - h)),
        paint,
      );
    }
  }

  @override
  bool shouldRepaint(_Strip old) =>
      old.history != history || old.ink != ink || old.alert != alert;
}
