// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:math' as math;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import 'connection.dart';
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
        raw['version'] is! String ||
        raw['incidents'] is! int ||
        raw['since'] is! int ||
        raw['observation'] is! String ||
        raw['timeline'] is! String ||
        raw['open'] is! bool ||
        raw['persisted'] is! bool) {
      return null;
    }
    for (final key in [
      'score',
      'score5m',
      'downLoss',
      'startLoss',
      'repeatLoss',
      'slowLoss',
      'openLoss',
    ]) {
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
                  final compact = box.maxHeight < 650;
                  final height = compact ? 50.0 : 64.0;
                  final width = math.min(176.0, box.maxWidth);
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
  String time(String key) => _duration(s.number(key));
  String percent(String key) =>
      s.number(key) == null ? '—' : '${s.value(key)}%';
  late final danger = Theme.of(context).colorScheme.error;
  late final status = switch (s.state) {
    'offline' => t('出口断网', 'Exit offline'),
    'online' => t('上网正常', 'Online'),
    'no-uplink' => t('本机没网', 'No local link'),
    'searching' => t('寻找出口', 'Searching'),
    'checking' => t('检测中', 'Checking'),
    _ => t('待观测', 'No reading'),
  };
  late final good = s.number('goodMs');
  late final bad = s.number('badMs');
  late final sample = good == null || bad == null ? null : good! + bad!;
  late final title = !s.live
      ? t('计分暂停', 'Paused')
      : (sample ?? 0) < 60000
      ? t('采样中', 'Sampling')
      : t('出口评分', 'Exit score');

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
    final n = s.count('incidents');
    return Padding(
      padding: EdgeInsets.symmetric(horizontal: 11, vertical: compact ? 5 : 8),
      child: Column(
        children: [
          Expanded(
            child: Row(
              children: [
                Expanded(
                  child: FittedBox(
                    fit: BoxFit.scaleDown,
                    alignment: Alignment.centerLeft,
                    child: Text(
                      s.value('score'),
                      style: style(25, color: ink, weight: FontWeight.w700),
                    ),
                  ),
                ),
                const SizedBox(width: 5),
                Expanded(
                  child: FittedBox(
                    fit: BoxFit.scaleDown,
                    alignment: Alignment.centerRight,
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.end,
                      children: [
                        Text(
                          '${s.state == "online" ? title : status}  ›',
                          style: style(12, color: ink),
                        ),
                        Text(
                          s.state == 'offline'
                              ? t(
                                  '第 $n 次 · ${time('currentMs')}',
                                  '#$n · ${time('currentMs')}',
                                )
                              : s.live
                              ? t('断网 $n 次', '$n outages')
                              : t('暂停 · $n 次', 'Paused · $n'),
                          style: style(12, color: s.open ? alert : ink),
                        ),
                      ],
                    ),
                  ),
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
    padding: const EdgeInsets.symmetric(vertical: 6),
    child: Row(
      children: [
        Expanded(
          flex: evidence == null ? 4 : 5,
          child: Text(label, style: style(13, color: context.muted)),
        ),
        if (evidence != null)
          Expanded(
            flex: 4,
            child: Text(evidence, textAlign: TextAlign.right, style: style(13)),
          ),
        const SizedBox(width: 8),
        Flexible(
          flex: evidence == null ? 6 : 3,
          fit: FlexFit.tight,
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
    padding: const EdgeInsets.only(top: 21, bottom: 5),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        const Divider(),
        const SizedBox(height: 14),
        Text(text, style: style(15, weight: FontWeight.w700)),
      ],
    ),
  );

  Widget note(String text) => Padding(
    padding: const EdgeInsets.only(top: 5),
    child: Text(
      text,
      style: style(12, color: context.muted).copyWith(height: 1.5),
    ),
  );

  Widget loss(String label, String key, String evidence) {
    final n = s.number(key);
    final lost = (n ?? 0) > 0;
    return row(
      label,
      n == null ? '—' : '${lost ? '−' : ''}${s.value(key)}',
      evidence: evidence,
      warning: lost,
    );
  }

  Iterable<Widget> history() sync* {
    final recent = s._map['recent'];
    if (recent is! String || recent.isEmpty) return;
    yield section(t('最近的出口断网', 'Recent exit outages'));
    for (final entry in recent.split('|')) {
      final parts = entry.split(',').map(int.tryParse).toList();
      if (parts.length != 6 || parts.contains(null)) continue;
      final result = switch (parts[2]) {
        1 => t('未恢复', 'Open'),
        2 => t('中断待确认', 'Interrupted'),
        3 => t('自动恢复', 'Recovered'),
        4 => t('重连后正常', 'Reconnected'),
        _ => null,
      };
      if (result == null) continue;
      final repeat = parts[3] == 1 ? t('复发 · ', 'Repeat · ') : '';
      final path = parts[4] == 1 ? t('中继', 'Relay') : t('直连', 'Direct');
      final count = parts[5];
      yield Padding(
        padding: const EdgeInsets.only(bottom: 8),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            row(
              _date(parts[0]),
              '$repeat$result · ${_duration(parts[1])}',
              warning: parts[2] == 1,
            ),
            Text(
              t(
                '断网时走$path · 失败判定 $count 次',
                '$path at onset · Failed verdicts $count',
              ),
              style: style(12, color: context.muted),
            ),
          ],
        ),
      );
    }
  }

  Widget details(ScrollController scroll, VoidCallback close) {
    final score = s.number('score'), five = s.number('score5m');
    final delta = (score == null || five == null) ? null : score - five;
    final trend = delta == null
        ? '—'
        : '${delta > 0 ? '+' : ''}${delta.toStringAsFixed(2)}';
    final restored = s.number('recoveries') ?? 0;
    final closed = (s.number('incidents') ?? 0) > (s.open ? 1 : 0);
    final mean = restored == 0
        ? null
        : (s.number('recoveredMs') ?? 0) / restored;
    final fee = time('eventMs'), limit = time('leaseMs');
    final n = s.count('incidents'), f = s.count('failures');
    final version = s._map['version'];
    return Column(
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(18, 5, 6, 3),
          child: Row(
            children: [
              Mark(s.live, color: s.state == 'offline' ? danger : null),
              const SizedBox(width: 8),
              Expanded(
                child: Text(
                  s.name,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: style(16, weight: FontWeight.w700),
                ),
              ),
              Text(
                status,
                style: style(
                  13,
                  color: s.state == 'offline' ? danger : context.muted,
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
              padding: const EdgeInsets.fromLTRB(18, 14, 18, 22),
              children: [
                Row(
                  children: [
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Text(
                            t('$title · 近 60 秒', '$title · 60 s'),
                            style: style(12, color: context.muted),
                          ),
                          FittedBox(
                            fit: BoxFit.scaleDown,
                            child: Text(
                              s.value('score'),
                              style: style(42, weight: FontWeight.w700),
                            ),
                          ),
                        ],
                      ),
                    ),
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.end,
                        children: [
                          Text(
                            t(
                              '近 5 分钟  ${s.value('score5m')}',
                              '5 min  ${s.value('score5m')}',
                            ),
                            style: style(14),
                          ),
                          Text(
                            t('分差  $trend', 'Difference  $trend'),
                            style: style(
                              14,
                              color: (delta ?? 0) < 0 ? danger : context.muted,
                            ),
                          ),
                        ],
                      ),
                    ),
                  ],
                ),
                if (score == null)
                  note(
                    t(
                      '还没有有效观测。使用出口上网后开始计分。',
                      'Waiting for traffic through this exit.',
                    ),
                  )
                else if (!s.live)
                  note(
                    t(
                      '未确认出口上网状态，保留上次得分。',
                      'No fresh verdict. Showing the last score.',
                    ),
                  ),
                if (s._map['persisted'] != true)
                  note(
                    t(
                      '本机未能保存记录，重启后数据可能丢失。',
                      'History could not be saved on this device.',
                    ),
                  ),
                row(
                  t('累计出口断网', 'Exit outages'),
                  t('$n 次 · 失败判定 $f 次', '$n · $f failures'),
                  warning: s.open,
                ),
                if (s.open)
                  row(
                    t('本次已确认断网', 'Open outage'),
                    time('currentMs'),
                    warning: true,
                  ),
                const SizedBox(height: 5),
                strip(context.live, danger, 24),
                note(
                  t(
                    '最近 60 秒 · 高柱正常，红柱断网，矮柱未计分',
                    'Last 60 s · High bars online, red offline, low unscored',
                  ),
                ),
                section(
                  t('实时扣分 · 近 60 秒有效观测', 'Deductions · 60 measured seconds'),
                ),
                row(
                  t('正常 / 有效时长', 'Online / measured'),
                  '${time('goodMs')} / ${_duration(sample)}',
                ),
                loss(t('断网时长', 'Time offline'), 'downLoss', time('badMs')),
                loss(
                  t('新增断网', 'New outages'),
                  'startLoss',
                  '${s.count('starts')} × $fee',
                ),
                loss(
                  t('一分钟内复发', 'Repeat within 1 min'),
                  'repeatLoss',
                  '${s.count('repeats')} × $fee',
                ),
                loss(
                  t('单次超过 $limit', 'Beyond $limit'),
                  'slowLoss',
                  time('slowMs'),
                ),
                loss(t('尚未恢复', 'Still open'), 'openLoss', time('pendingMs')),
                note(
                  t(
                    '得分 = 100 × 正常时长 ÷（正常时长 + 上述五项时长）。恢复时解除“尚未恢复”扣分，其他扣分随有效观测移出窗口。',
                    'Score = 100 × online time ÷ (online time + five costs above). Recovery clears the open cost. Other costs expire with new readings.',
                  ),
                ),
                section(t('近 5 分钟有效观测', 'Last 5 measured minutes')),
                row(
                  t('正常 / 断网', 'Online / offline'),
                  '${time('fiveGoodMs')} / ${time('fiveBadMs')}',
                ),
                row(t('新增断网', 'New outages'), s.count('fiveStarts')),
                section(
                  t('此出口累计 · 版本 $version', 'This exit · Version $version'),
                ),
                note(
                  t(
                    '开始于 ${_date(s.number('since')?.toInt())}',
                    'Since ${_date(s.number('since')?.toInt())}',
                  ),
                ),
                row(
                  t('判定总数 / 失败', 'Verdicts / failed'),
                  '${s.count('observations')} / $f',
                ),
                row(
                  t('断网 / 复发', 'Outages / repeats'),
                  '$n / ${s.count('relapses')}',
                ),
                row(
                  t('正常 / 断网时长', 'Online / offline'),
                  '${time('onlineMs')} / ${time('offlineMs')}',
                ),
                row(t('实测可用率', 'Availability'), percent('availability')),
                row(
                  t('每百小时断网折算', 'Outages per 100 measured hours'),
                  s.value('per100h'),
                ),
                row(
                  t('自动恢复 / 观测中断', 'Auto-recovered / interrupted'),
                  '${s.count('recoveries')} / ${s.count('interrupted')}',
                ),
                row(
                  t('自动恢复占全部断网', 'Auto-recovery rate'),
                  percent('recoveryRate'),
                ),
                row(t('平均自动恢复耗时', 'Mean auto-recovery'), _duration(mean)),
                row(
                  t('上次结束 / 最长断网', 'Last closed / longest'),
                  '${closed ? time('lastMs') : '—'} / ${time('longestMs')}',
                ),
                ...history(),
                section(t('观测覆盖 · 以下时长不扣分', 'Coverage · Unscored time')),
                row(t('有效观测占比', 'Measured share'), percent('coverage')),
                row(
                  t('本机没网', 'Local link down'),
                  '${s.count('localDrops')}${t(" 次", "×")} · ${time('localDownMs')}',
                ),
                row(
                  t('寻找出口', 'Searching for exit'),
                  '${s.count('peerDrops')}${t(" 次", "×")} · ${time('unreachableMs')}',
                ),
                row(
                  t('检测中 / 无结果', 'Checking / unknown'),
                  '${time('checkingMs')} / ${time('unknownMs')}',
                ),
                row(t('距上次判定', 'Last verdict age'), time('ageMs')),
                row(t('当前状态持续', 'Time in current state'), time('stateMs')),
                note(
                  t(
                    '按需检测。一次判定最多有效 $limit。连续失败只计一次断网，确认恢复后才重新计次。重连后的恢复单列。',
                    'On demand. Each reading lasts up to $limit. Consecutive failures count once until confirmed online. Restarts are tracked separately.',
                  ),
                ),
              ],
            ),
          ),
        ),
      ],
    );
  }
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
        '-' => .65,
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
