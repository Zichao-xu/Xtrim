// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:math' as math;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import 'connection.dart';
import 'frame.dart' show Frame;
import 'look.dart';

/// Read-only snapshot from the selected exit. Only the core keeps time,
/// decides what counts as an outage and awards or deducts points.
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
        raw['schema'] != 2 ||
        raw['version'] is! String ||
        raw['incidents'] is! int ||
        raw['since'] is! int ||
        raw['observation'] is! String ||
        raw['timeline'] is! String ||
        raw['open'] is! bool ||
        raw['persisted'] is! bool) {
      return null;
    }
    for (final key in ['score', 'downLoss', 'searchLoss']) {
      final value = raw[key];
      if (!raw.containsKey(key) ||
          (value == null) != (raw['score'] == null) ||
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
  bool get live => state == 'online' || state == 'offline';
  bool get open => _map['open'] == true;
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

String _duration(num? ms, {bool clock = false}) {
  if (ms == null) return '—';
  if (clock || ms > 300000) {
    final d = Duration(milliseconds: ms.round());
    String pad(int x) => (x % 60).toString().padLeft(2, '0');
    return '${d.inHours}:${pad(d.inMinutes)}:${pad(d.inSeconds)}';
  }
  return '${(ms / 1000).toStringAsFixed(ms % 1000 == 0 ? 0 : 2)} s';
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
  String time(String key, {bool clock = false}) =>
      _duration(s.number(key), clock: clock);
  String percent(String key) =>
      s.number(key) == null ? '—' : '${s.value(key)}%';
  String count(String key) {
    final n = s.count(key);
    return t('$n 次', n == '1' ? '1 time' : '$n times');
  }

  late final danger = Theme.of(context).colorScheme.error;
  late final status = switch (s.state) {
    'offline' => t('出口断网', 'Exit offline'),
    'online' => t('上网正常', 'Online'),
    'no-uplink' => t('本机没网', 'No local link'),
    'searching' => t('寻找出口', 'Searching'),
    'checking' => t('检测中', 'Checking'),
    _ => t('待判定', 'Unconfirmed'),
  };
  late final insufficient = s.number('score') == null;
  late final noGrade = t('数据不足', 'Insufficient data');
  late final incidents = s.count('incidents');
  late final outage = s.state == 'offline';
  late final searching = s.state == 'searching';
  late final stateTime = s.state == s._map['observation']
      ? time('stateMs')
      : '—';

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
    final label = t('累计分', 'Overall');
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
                          color: outage ? alert : ink,
                          weight: FontWeight.w700,
                        ),
                      ),
                      Text(
                        t(
                          '断网 $incidents 次',
                          incidents == '1' ? '1 outage' : '$incidents outages',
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

  Widget row(
    String label,
    String value, {
    String? evidence,
    bool warning = false,
  }) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 5),
    child: Row(
      children: [
        Expanded(
          flex: evidence == null ? 5 : 4,
          child: Text(label, style: style(13, color: context.muted)),
        ),
        if (evidence != null)
          Expanded(
            flex: 4,
            child: Text(evidence, textAlign: TextAlign.right, style: style(13)),
          ),
        const SizedBox(width: 7),
        Expanded(
          flex: evidence == null ? 6 : 4,
          child: Text(
            value,
            textAlign: TextAlign.right,
            style: style(
              14,
              color: warning ? danger : context.ink,
              weight: FontWeight.w600,
            ),
          ),
        ),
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

  Widget loss(String label, String key, String duration) {
    final lost = (s.number(key) ?? 0) > 0;
    return row(
      label,
      '${lost ? '−' : ''}${s.value(key)}',
      evidence: time(duration),
      warning: lost,
    );
  }

  Iterable<Widget> current() sync* {
    final failures = s.count('failures');
    yield Row(
      children: [
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(
                t('累计稳定分', 'Overall stability'),
                style: style(13, color: context.muted),
              ),
              FittedBox(
                fit: BoxFit.scaleDown,
                child: Text(
                  insufficient ? noGrade : s.value('score'),
                  style: style(insufficient ? 25 : 40, weight: FontWeight.w700),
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
    yield row(
      t('累计断网', 'Exit outages'),
      t(
        '$incidents 次 · 失败判定 $failures 次',
        '$incidents outages · $failures failures',
      ),
      warning: outage,
    );
    if (s.open) {
      yield row(
        t('本次已确认断网', 'Confirmed in open outage'),
        time('currentMs'),
        warning: true,
      );
    }
    if (searching) {
      yield note(
        t(
          '正在寻找出口。寻找时长计入考核，不能据此确认出口断网。',
          'Searching counts toward the score. It does not establish an outage.',
        ),
      );
    } else if (!s.live) {
      yield note(
        t(
          '当前时段不参与计分，暂时无法确认出口能否上网。',
          'Scoring is paused until a new verdict or exit search.',
        ),
      );
    }
    if (insufficient) {
      final minimum = time('minMs');
      yield note(
        t(
          '需至少 $minimum 计分时长和一次上网判定，且待判定时长少于计分时长。',
          'Requires $minimum of scored time, an internet verdict and less time pending than scored.',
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

  Iterable<Widget> recent() sync* {
    yield section(t('本次连接 · 近期变化', 'Recent activity · This session'));
    yield strip(context.live, danger, 24);
    yield note(
      t(
        '最近 60 秒 · 高柱正常，红柱断网，中柱寻找，低柱未计分。',
        'Last 60 s · High bars online, red offline, medium searching, low unscored.',
      ),
    );
    yield row(
      t('监测时长', 'Monitored'),
      t('近 5 分钟', 'Last 5 min'),
      evidence: t('近 60 秒', 'Last 60 s'),
    );
    for (final (label, key) in [
      (t('合计', 'Total'), 'Ms'),
      (t('上网正常', 'Online'), 'OnlineMs'),
      (t('确认断网', 'Offline'), 'OfflineMs'),
      (t('寻找出口', 'Searching'), 'SearchMs'),
      (t('本机没网', 'Local link down'), 'LocalMs'),
      (t('待判定', 'Pending'), 'OtherMs'),
      (t('新增断网', 'Outages'), 'Outages'),
      (t('开始寻找', 'Searches'), 'Searches'),
    ]) {
      final format = key.endsWith('Ms') ? time : count;
      yield row(label, format('five$key'), evidence: format('minute$key'));
    }
  }

  Iterable<Widget> assessment() sync* {
    final version = s._map['version'];
    final since = _date(s.number('since')?.toInt());
    yield section(
      t('累计考核 · 版本 $version', 'Overall stability · Version $version'),
    );
    yield note(t('从 $since 开始，仅统计此出口。', 'This exit only, since $since.'));
    yield row(
      t('监测 / 计分时长', 'Monitored / scored'),
      '${time('monitoredMs', clock: true)} / ${time('assessedMs', clock: true)}',
    );
    yield row(t('计分覆盖率', 'Scored share'), percent('scoreCoverage'));
    yield row(t('上网判定覆盖率', 'Verdict coverage'), percent('coverage'));
    yield row(
      t('已判定时段可用率', 'Availability with verdict'),
      percent('availability'),
    );
    yield row(t('上网正常', 'Online'), time('onlineMs'));
    yield loss(t('确认断网', 'Offline'), 'downLoss', 'offlineMs');
    yield loss(t('寻找出口', 'Searching'), 'searchLoss', 'unreachableMs');
    yield note(
      t(
        '累计分 = 100 × 正常时长 ÷ 计分时长。正常、断网和寻找分别计时。寻找出口单独扣分，不增加断网次数。',
        'Overall = 100 × online time ÷ scored time. Each interval counts once. Searching lowers the score without adding an outage.',
      ),
    );
    yield row(t('寻找次数', 'Searches'), count('peerDrops'));
    yield row(
      t('本机没网', 'Local link down'),
      '${count('localDrops')} · ${time('localDownMs')}',
    );
    yield row(
      t('检测中 / 未知', 'Checking / unknown'),
      '${time('checkingMs')} / ${time('unknownMs')}',
    );
    yield row(t('距上次判定', 'Last verdict age'), time('ageMs'));
    yield note(
      t(
        '本机没网、检测中和未知时段不扣分。一次判定最多有效 ${time('leaseMs')}。',
        'Local link loss, checks and unknown periods are unscored. A verdict lasts at most ${time('leaseMs')}.',
      ),
    );
  }

  Iterable<Widget> recovery() sync* {
    final n = s.number('recoveries') ?? 0;
    final total = s.number('recoveredMs');
    yield section(t('断网与恢复', 'Outages and recovery'));
    yield row(t('复发次数', 'Repeat outages'), count('relapses'));
    yield row(t('单次最长确认断网', 'Longest confirmed outage'), time('longestMs'));
    yield row(t('连续观测自动恢复', 'Observed recoveries'), count('recoveries'));
    yield row(
      t('平均自动恢复间隔', 'Mean observed recovery'),
      _duration(n == 0 || total == null ? null : total / n),
    );
    yield row(t('观测有缺口后恢复', 'Recovered after a gap'), count('gapped'));
    yield row(t('跨重连中断', 'Interrupted by restart'), count('interrupted'));
    if ((s.number('legacyRecoveries') ?? 0) > 0) {
      yield row(t('旧版恢复记录', 'Earlier recoveries'), count('legacyRecoveries'));
      yield note(
        t(
          '旧版恢复间隔未知，不计入平均值。',
          'Earlier records have no verified elapsed time and are excluded from the mean.',
        ),
      );
    }
    yield note(
      t(
        '连续失败只计一次断网。平均恢复间隔只含同次连接中连续观测的自动恢复，跨重连的记录可能尚未结束。',
        'Consecutive failures count once. Only uninterrupted same-session recoveries enter the mean. Restarted sessions may have open incidents.',
      ),
    );
  }

  Iterable<Widget> history() sync* {
    final recent = s._map['recent'];
    if (recent is! String || recent.isEmpty) return;
    yield section(t('最近的出口断网', 'Recent exit outages'));
    yield note(
      t(
        '间隔从首次确认断网算到确认恢复或现在。观测有缺口时，只统计已确认的断网时长。',
        'Elapsed time runs from the first offline verdict until recovery or now. Only confirmed offline time counts through gaps.',
      ),
    );
    for (final entry in recent.split('|')) {
      final parts = entry.split(',').map(int.tryParse).toList();
      if (parts.length != 7 || parts.contains(null)) continue;
      final result = switch (parts[2]) {
        1 => t('尚未恢复', 'Open'),
        2 => t('中断待确认', 'Interrupted'),
        3 => t('自动恢复', 'Recovered'),
        4 => t('重连后正常', 'Reconnected'),
        5 => t('旧版已恢复', 'Earlier recovery'),
        6 => t('观测有缺口后恢复', 'Recovered after a gap'),
        7 => t('观测有缺口 · 未恢复', 'Open with a gap'),
        _ => null,
      };
      if (result == null) continue;
      final repeat = parts[3] == 1 ? t('复发 · ', 'Repeat · ') : '';
      final path = parts[4] == 1 ? t('中继', 'Relay') : t('直连', 'Direct');
      final count = parts[5];
      final elapsed = parts[6]!;
      final span = elapsed < 0 || parts[2] == 5
          ? t('未知', 'Unknown')
          : _duration(elapsed);
      final down = _duration(parts[1]);
      yield Padding(
        padding: const EdgeInsets.only(bottom: 7),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            row(_date(parts[0]), '$repeat$result', warning: parts[2] == 1),
            Text(
              t(
                '断网时走$path · 失败判定 $count 次',
                '$path at onset · Failed verdicts $count',
              ),
              style: style(12, color: context.muted),
            ),
            Text(
              t(
                '已确认断网 $down · 间隔 $span',
                'Confirmed offline $down · Elapsed $span',
              ),
              style: style(12, color: context.muted),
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
            Mark(s.live, color: outage ? danger : null),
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
                style: style(13, color: outage ? danger : context.muted),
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
            children: [
              ...current(),
              ...recent(),
              ...assessment(),
              ...recovery(),
              ...history(),
            ],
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
        '-' => .7,
        'P' => .5,
        '' => .08,
        _ => .22,
      };
      paint.color = switch (state) {
        '+' => ink,
        '-' => alert,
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
