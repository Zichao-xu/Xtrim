// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:io';
import 'dart:ui' as ui;

import 'package:axis/main.dart';
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:xtrim_ui/frame.dart';
import 'package:xtrim_ui/look.dart';

final exit = 'a' * 64;
final other = 'b' * 64;
const screen = ValueKey('screen');

// Schema 3 reports for the same exit, as the core prints them. Twenty hours on this exit, one bad hour.
final metrics = <String, Object?>{
  'schema': 3,
  'observation': 'online',
  'stateMs': 1920000,
  'score': 95.00,
  'unproven': false,
  'persisted': true,
  'hourScore': 83.33,
  'hourOnlineMs': 3540000,
  'hourOfflineMs': 12000,
  'hourLostMs': 28000,
  'hourLocalMs': 8000,
  'hourOtherMs': 12000,
  'hourOutages': 1,
  'hourLosses': 2,
  'dayScore': 95.00,
  'dayOnlineMs': 71940000,
  'dayOfflineMs': 12000,
  'dayLostMs': 48000,
  'dayLocalMs': 60000,
  'dayOtherMs': 14340000,
  'dayOutages': 1,
  'dayLosses': 2,
  'weekScore': 88.10,
  'weekOnlineMs': 402840000,
  'weekOfflineMs': 95000,
  'weekLostMs': 265000,
  'weekLocalMs': 540000,
  'weekOtherMs': 100800000,
  'weekOutages': 6,
  'weekLosses': 19,
  'timeline': '++++++++++++++-PP+++++++++L++??+++++++++++++++++++++++++++++',
  'recent':
      '1798678770,4000,3,2,1|1798678724,24000,3,3,0|1798678580,61000,3,6,0|1798670000,4000,2,1,0',
};

// Broken a moment ago. A good day cannot hide it.
final backMetrics = {
  ...metrics,
  'stateMs': 28000,
  'score': 59.00,
  'unproven': true,
  'hourScore': 75.00,
  'hourLosses': 3,
  'dayScore': 90.00,
  'dayLosses': 3,
  'recent': '1798679900,9000,3,2,0|1798678770,4000,3,2,1',
};

// Ten seconds without a path. Too short to grade.
final searchingMetrics = <String, Object?>{
  'schema': 3,
  'observation': 'searching',
  'stateMs': 10000,
  'score': null,
  'unproven': false,
  'persisted': true,
  for (final span in ['hour', 'day', 'week']) ...{
    '${span}Score': null,
    '${span}OnlineMs': 0,
    '${span}OfflineMs': 0,
    '${span}LostMs': 10000,
    '${span}LocalMs': 0,
    '${span}OtherMs': 2000,
    '${span}Outages': 0,
    '${span}Losses': 0,
  },
  'timeline': '?' * 60,
  'recent': '',
};

// Two minutes on, the exit has never connected. That is a failure to grade, not missing data.
final unreachableMetrics = {
  ...searchingMetrics,
  'stateMs': 120000,
  'score': 0.0,
  'unproven': true,
  for (final span in ['hour', 'day', 'week']) ...{
    '${span}Score': 0.0,
    '${span}LostMs': 120000,
    '${span}Losses': 1,
  },
  'timeline': '${'?' * 58}PP',
  'recent': '1798678770,120000,1,2,0',
};

Map<String, dynamic> status({
  String? path = 'direct',
  String? internet = 'online',
  String? notified,
  String? selected,
  bool active = true,
  bool purity = false,
}) => {
  'state': 'up',
  'ip': '10.77.0.1',
  'selected': selected ?? exit,
  'purity': purity,
  'strict': purity,
  'notifiedExit': notified,
  'peers': <Map<String, dynamic>>[
    {
      'ip': '10.77.0.2',
      'name': '家里网关',
      'exitId': exit,
      'active': active,
      'rtt': 24,
      'path': ?path,
      'internet': ?internet,
    },
    {
      'ip': '10.77.0.3',
      'name': '办公电脑',
      'exitId': other,
      'active': true,
      'path': 'relay',
    },
    {
      'ip': '10.77.0.4',
      'name': '家庭存储',
      'active': true,
      'path': 'direct',
      'rtt': 12,
    },
  ],
};

Future<void> pump(WidgetTester t) async {
  await t.pump(const Duration(seconds: 1));
  await t.pumpAndSettle();
}

bool _captureFontsLoaded = false;

Future<void> open(
  WidgetTester t,
  Map<String, dynamic> sample, {
  bool tv = false,
}) async {
  if (!_captureFontsLoaded &&
      Platform.environment['XTRIM_SHOTS'] != null &&
      Platform.isMacOS) {
    await t.runAsync(() async {
      final font = await File(
        '/System/Library/Fonts/STHeiti Light.ttc',
      ).readAsBytes();
      for (final family in [
        'Roboto',
        'CupertinoSystemText',
        'CupertinoSystemDisplay',
      ]) {
        await (FontLoader(
          family,
        )..addFont(Future.value(ByteData.sublistView(font)))).load();
      }
      await (FontLoader(
        'MaterialIcons',
      )..addFont(rootBundle.load('fonts/MaterialIcons-Regular.otf'))).load();
    });
    _captureFontsLoaded = true;
  }
  t.view.devicePixelRatio = 1;
  t.view.physicalSize = const Size(390, 844);
  addTearDown(t.view.reset);
  t.binding.defaultBinaryMessenger.setMockMethodCallHandler(
    const MethodChannel('xtrim/mesh'),
    (call) async {
      expect(call.method, 'status');
      return sample;
    },
  );
  await t.pumpWidget(
    RepaintBoundary(
      key: screen,
      child: XtrimApp(tv: tv),
    ),
  );
  await t.pumpAndSettle();
}

// Optional local captures of the real widget tree, using mock native reports.
Future<void> capture(WidgetTester t, String name) async {
  final folder = Platform.environment['XTRIM_SHOTS'];
  if (folder == null) return;
  final boundary = t.renderObject<RenderRepaintBoundary>(find.byKey(screen));
  await t.runAsync(() async {
    final image = await boundary.toImage(pixelRatio: 2);
    final data = await image.toByteData(format: ui.ImageByteFormat.png);
    image.dispose();
    await Directory(folder).create(recursive: true);
    await File('$folder/$name.png').writeAsBytes(data!.buffer.asUint8List());
  });
}

void main() {
  testWidgets(
    'missing labels use the address until the real name arrives',
    (t) async {
      final sample = status();
      final peer = sample['peers'].first as Map<String, dynamic>;
      peer['name'] = 'member-0123456789ab';
      await open(t, sample);
      expect(find.textContaining('member-'), findsNothing);
      expect(find.textContaining('未命名设备'), findsNothing);
      expect(find.text('10.77.0.2'), findsWidgets);
      peer['name'] = 'Studio-Mac';
      await pump(t);
      expect(find.text('Studio-Mac'), findsWidgets);
      await t.pumpWidget(const SizedBox.shrink());
    },
    variant: const TargetPlatformVariant({
      TargetPlatform.iOS,
      TargetPlatform.android,
    }),
  );

  testWidgets(
    'live score follows only the current exit and foreground page',
    (t) async {
      final sample = status();
      final peer = sample['peers'].first as Map<String, dynamic>;
      final badge = find.byKey(const ValueKey('exit-score-badge'));
      final details = find.byKey(const ValueKey('exit-score-details'));
      await open(t, sample);
      expect(badge, findsNothing); // Legacy provider.

      peer.addAll({'connection': 'connected', 'exitMetrics': metrics});
      await pump(t);
      expect(badge, findsOneWidget);
      expect(find.textContaining('95.00', findRichText: true), findsWidgets);
      final platform = Theme.of(t.element(badge)).platform.name;
      await capture(t, 'mobile-score-$platform');
      await t.tap(find.byType(Plate));
      await t.pumpAndSettle();
      expect(find.text('可用出口'), findsOneWidget);
      expect(
        find.byKey(const ValueKey('exit-score-badge'), skipOffstage: false),
        findsOneWidget,
      );
      await t.tap(badge);
      await t.pumpAndSettle();
      expect(details, findsOneWidget);
      final list = find.descendant(
        of: details,
        matching: find.byType(Scrollable),
      );
      Future<void> show(Finder text, {double step = 200}) async {
        await t.scrollUntilVisible(text, step, scrollable: list);
        await t.pumpAndSettle();
      }

      for (final text in ['近 1 小时', '近 24 小时', '近 7 天']) {
        expect(
          find.descendant(of: details, matching: find.text(text)),
          findsOneWidget,
        );
      }
      expect(find.text('83.33'), findsOneWidget);
      expect(find.text('88.10'), findsOneWidget);
      expect(find.text('19 次'), findsOneWidget);
      await capture(t, 'mobile-score-details-$platform');
      peer['exitMetrics'] = backMetrics;
      await pump(t);
      expect(find.textContaining('连续稳定 5 分钟才算恢复'), findsOneWidget);
      expect(find.text('59.00'), findsOneWidget);
      expect(find.text('90.00'), findsOneWidget); // The day itself, uncapped.
      expect(find.text('刚恢复'), findsOneWidget);
      peer['exitMetrics'] = metrics;
      await pump(t);
      expect(find.text('刚恢复'), findsNothing);
      await show(find.textContaining('断过的那一段整段作废'));
      await show(find.text('出口断网、未连上出口 · 24 s'));
      await show(find.text('未连上出口 · 最长 61 s'));
      await show(find.text('直连 · 本机重连前未恢复'));
      expect(find.text('中继 · 已恢复'), findsOneWidget);
      await capture(t, 'mobile-score-history-$platform');
      sample['selected'] = other; // Previous exit's report still present.
      await pump(t);
      expect(details, findsNothing);
      expect(badge, findsNothing);
      await t.tap(find.byType(BackButton));
      await t.pumpAndSettle();

      sample['selected'] = exit;
      peer['internet'] = 'offline';
      await pump(t);
      expect(find.byType(AlertDialog), findsOneWidget);
      expect(badge, findsNothing);
      peer['internet'] = 'online';
      await pump(t);
      expect(find.byType(AlertDialog), findsNothing);
      expect(badge, findsOneWidget);
      for (final partial in <Map<String, dynamic>>[
        {'selected': ''},
        {'selected': exit, 'ip': null},
        {'ip': '10.77.0.1', 'reconnect': true},
        {'state': 'off', 'reconnect': false},
      ]) {
        sample.addAll(partial);
        await pump(t);
        expect(badge, findsNothing);
      }
      await t.pumpWidget(const SizedBox.shrink());
    },
    variant: const TargetPlatformVariant({
      TargetPlatform.iOS,
      TargetPlatform.android,
    }),
  );

  testWidgets(
    'score has no default grade, stays draggable and handles back first',
    (t) async {
      final sample = status();
      final peer = sample['peers'].first as Map<String, dynamic>;
      final badge = find.byKey(const ValueKey('exit-score-badge'));
      final details = find.byKey(const ValueKey('exit-score-details'));
      peer.addAll({
        'connection': 'connected',
        'exitMetrics': {...metrics, 'score': 'unknown'},
      });
      await open(t, sample);
      expect(badge, findsNothing);
      peer['exitMetrics'] = {...metrics, 'schema': 2, 'score': 100.0};
      await pump(t);
      expect(badge, findsNothing);
      peer.addAll({
        'internet': 'unknown',
        'connection': 'searching',
        'exitMetrics': searchingMetrics,
      });
      t.view.physicalSize = const Size(320, 568);
      await pump(t);
      expect(
        find.descendant(of: badge, matching: find.text('—')),
        findsOneWidget,
      );
      expect(find.textContaining('数据不足'), findsOneWidget);
      peer['exitMetrics'] = unreachableMetrics;
      await pump(t);
      expect(find.textContaining('数据不足'), findsNothing);
      for (final text in ['0.00', '未连上出口  ›', '断开 1 次']) {
        expect(
          find.descendant(of: badge, matching: find.text(text)),
          findsOneWidget,
        );
      }
      await capture(t, 'mobile-exit-unreachable-badge');
      await t.tap(badge);
      await t.pumpAndSettle();
      expect(find.textContaining('分不清是它离线，还是中间线路不通'), findsOneWidget);
      expect(find.text('120 s'), findsNWidgets(4));
      await capture(t, 'mobile-exit-unreachable');
      await t.binding.handlePopRoute();
      await t.pumpAndSettle();
      expect(t.getRect(badge).overlaps(t.getRect(find.text('发送'))), isFalse);
      await t.drag(badge, const Offset(-480, 700));
      await t.pumpAndSettle();
      final moved = t.getRect(badge);
      expect(moved.left, greaterThanOrEqualTo(0));
      expect(moved.bottom, inInclusiveRange(400, 568));
      peer.addAll({
        'exitMetrics': metrics,
        'connection': 'connected',
        'internet': 'online',
      });
      await pump(t);
      expect(t.getRect(badge), moved);
      t.view.physicalSize = const Size(1180, 820);
      await pump(t);
      await t.tap(find.text('办公电脑'));
      await t.pumpAndSettle();
      expect(find.widgetWithText(Plate, '10.77.0.3'), findsOneWidget);
      await t.tap(badge);
      await t.pumpAndSettle();
      expect(details, findsOneWidget);
      await t.binding.handlePopRoute();
      await t.pumpAndSettle();
      expect(details, findsNothing);
      expect(find.widgetWithText(Plate, '10.77.0.3'), findsOneWidget);
      await t.binding.handlePopRoute();
      await t.pumpAndSettle();
      expect(find.widgetWithText(Plate, '出口节点'), findsOneWidget);
      await t.pumpWidget(const SizedBox.shrink());
    },
  );

  testWidgets('TV score leaves navigation and the pinned exit intact', (
    t,
  ) async {
    final sample = status(purity: true);
    sample['peers'].first.addAll({
      'connection': 'searching',
      'exitMetrics': metrics,
    });
    await open(t, sample, tv: true);
    t.view.physicalSize = const Size(960, 540);
    await pump(t);
    expect(find.byKey(const ValueKey('exit-score-badge')), findsOneWidget);
    await t.sendKeyEvent(LogicalKeyboardKey.gameButtonA);
    await t.pumpAndSettle();
    expect(find.text('可用出口'), findsOneWidget);
    expect(t.widget<Plate>(find.byType(Plate)).onTap, isNull);
    await t.pumpWidget(const SizedBox.shrink());
  });

  testWidgets('path, exit and internet status follow the active report', (
    t,
  ) async {
    final sample = status();
    await open(t, sample);
    expect(find.text('出口 · 直连'), findsOneWidget);
    expect(find.text('中继'), findsOneWidget);
    expect(find.text('直连 · 12 ms'), findsOneWidget);
    await capture(t, 'mobile-paths');
    await t.tap(find.byType(Plate));
    await t.pumpAndSettle();
    expect(find.text('直连'), findsOneWidget);
    expect(find.text('中继'), findsOneWidget);
    await capture(t, 'mobile-exits');
    await t.tap(find.byType(BackButton));
    await t.pumpAndSettle();
    await t.tap(find.text('家里网关').last); // member row, below the current exit
    await t.pumpAndSettle();
    expect(find.text('往返延迟'), findsOneWidget);
    sample.addAll(status(path: 'relay'));
    await pump(t);
    expect(find.text('出口 · 中继', findRichText: true), findsOneWidget);
    expect(find.text('往返延迟'), findsNothing);
    await capture(t, 'mobile-peer');
    sample.addAll(
      status(path: 'recovering', internet: 'unknown', active: false),
    );
    await pump(t);
    expect(find.textContaining('正在恢复与出口'), findsOneWidget);
    await t.tap(find.byType(BackButton));
    await t.pumpAndSettle();
    expect(find.text('出口 · 正在恢复'), findsOneWidget);
    await capture(t, 'mobile-recovering');
    sample.addAll(status(path: 'unknown', active: false, internet: 'offline'));
    await pump(t);
    expect(find.text('离线'), findsNothing);
    expect(find.byType(AlertDialog), findsNothing);
    sample.addAll(status(path: null, internet: null));
    await pump(t);
    expect(find.textContaining('系统 DNS 经 家里网关'), findsOneWidget);
    expect(find.byType(AlertDialog), findsNothing);
    await t.pumpWidget(const SizedBox.shrink());
  });

  for (final plain in [false, true]) {
    testWidgets(
      'live connection overrides stale path, latency and exit warning (plain=$plain)',
      (t) async {
        plainLook.value = plain;
        addTearDown(() => plainLook.value = false);
        final sample = status(internet: 'offline');
        final peers = sample['peers'] as List;
        final gateway = peers.first as Map<String, dynamic>;
        for (final peer in peers) {
          peer['connection'] = 'no-uplink';
        }
        await open(t, sample);
        t.view.physicalSize = const Size(320, 568);
        await pump(t);
        expect(find.text('出口 · 本机没网'), findsOneWidget);
        expect(find.text('0 / 3 已接通'), findsOneWidget);
        expect(find.textContaining('已保留当前出口'), findsOneWidget);
        expect(find.textContaining(' ms'), findsNothing);
        expect(find.byType(AlertDialog), findsNothing);
        await capture(t, 'mobile-no-uplink-$plain');
        await t.tap(find.byType(Plate));
        await t.pumpAndSettle();
        expect(find.text('本机没网'), findsWidgets);
        expect(t.widget<Line>(find.widgetWithText(Line, '办公电脑')).on, isFalse);
        expect(find.byIcon(Icons.check_rounded), findsOneWidget);
        for (final peer in peers) {
          peer['connection'] = 'searching';
        }
        await pump(t);
        expect(find.textContaining('未连上出口设备'), findsOneWidget);
        expect(find.byType(AlertDialog), findsNothing);
        await capture(t, 'mobile-exit-search-$plain');
        await t.tap(find.byType(BackButton));
        await t.pumpAndSettle();
        expect(find.text('未连上出口'), findsOneWidget);
        expect(find.text('出口 · 未连上'), findsOneWidget);
        await t.ensureVisible(find.byKey(const ValueKey('10.77.0.2')));
        await t.tap(find.byKey(const ValueKey('10.77.0.2')));
        await t.pumpAndSettle();
        expect(find.text('往返延迟'), findsNothing);
        expect(find.text('停用出口并重新连接'), findsOneWidget);
        expect(find.text('开启纯良并重连'), findsNothing);
        gateway['connection'] = 'future-value';
        await pump(t);
        expect(find.text('出口 · 待确认', findRichText: true), findsOneWidget);
        expect(find.textContaining('future-value'), findsNothing);
        expect(find.byType(AlertDialog), findsNothing);
        gateway.addAll({
          'connection': 'connected',
          'internet': 'online',
          'active': false,
        });
        await pump(t);
        expect(find.text('往返延迟'), findsOneWidget);
        await capture(t, 'mobile-connected-$plain');
        sample.remove('ip');
        sample.remove('peers');
        await pump(t);
        expect(find.text('连接待确认', findRichText: true), findsOneWidget);
        expect(find.text('往返延迟'), findsNothing);
        expect(find.text('离线'), findsNothing);
        await t.pumpWidget(const SizedBox.shrink());
      },
    );
  }

  for (final tv in [false, true]) {
    testWidgets('member connection changes in place without an exit (TV=$tv)', (
      t,
    ) async {
      final sample = status(selected: '', path: null);
      final peers = sample['peers'] as List;
      for (final peer in peers) {
        peer['connection'] = 'searching';
      }
      await open(t, sample, tv: tv);
      t.view.physicalSize = tv ? const Size(960, 540) : const Size(1180, 820);
      await pump(t);
      expect(find.text('未连上其他设备'), findsOneWidget);
      expect(find.text('0 / 3 已接通'), findsOneWidget);
      if (tv) {
        for (final key in [
          LogicalKeyboardKey.arrowDown,
          LogicalKeyboardKey.arrowDown,
          LogicalKeyboardKey.gameButtonA,
        ]) {
          await t.sendKeyEvent(key);
          await t.pumpAndSettle();
        }
      } else {
        await t.tap(find.text('家里网关'));
        await t.pumpAndSettle();
      }
      expect(find.text('网络地址'), findsOneWidget);
      expect(find.text('未连上', findRichText: true), findsWidgets);
      expect(
        t.widget<Line>(find.widgetWithText(Line, '设为出口节点并重连')).on,
        isFalse,
      );
      peers.first['connection'] = 'connected';
      await pump(t);
      expect(find.text('已接通', findRichText: true), findsWidgets);
      expect(t.widget<Line>(find.widgetWithText(Line, '设为出口节点并重连')).on, isTrue);
      await capture(t, tv ? 'mobile-tv' : 'mobile-tablet');
      if (tv) {
        await t.sendKeyEvent(LogicalKeyboardKey.gameButtonB);
        await t.pumpAndSettle();
      }
      expect(find.text('1 / 3 已接通'), findsOneWidget);
      peers.first['connection'] = null;
      await pump(t);
      expect(find.text('0 / 3 已接通'), findsOneWidget);
      expect(find.text('离线'), findsNothing);
      await t.pumpWidget(const SizedBox.shrink());
    });
  }

  testWidgets(
    'confirmed outage is shown once until the selected exit recovers',
    (t) async {
      final sample = status(internet: 'checking');
      await open(t, sample);
      expect(find.textContaining('正在检查出口'), findsOneWidget);
      expect(find.byType(AlertDialog), findsNothing);
      sample.addAll(status(internet: 'offline'));
      await pump(t);
      expect(find.text('出口在线，但无法上网'), findsOneWidget);
      await capture(t, 'mobile-offline-dialog');
      await t.tap(find.text('知道了'));
      await t.pumpAndSettle();
      expect(find.textContaining('手动切换'), findsOneWidget);
      await capture(t, 'mobile-offline');
      for (final report in [
        status(internet: 'unknown'),
        {'state': 'up'},
        status(internet: 'checking'),
        status(internet: 'offline', path: 'relay'),
      ]) {
        sample
          ..clear()
          ..addAll(report);
        await pump(t);
        expect(find.byType(AlertDialog), findsNothing);
        expect(find.textContaining('已恢复'), findsNothing);
      }
      sample.addAll(status());
      await pump(t);
      expect(find.text('出口上网已恢复'), findsOneWidget);
      await capture(t, 'mobile-restored');
      sample.addAll(status(internet: 'offline'));
      await pump(t);
      expect(find.textContaining('已恢复'), findsNothing);
      expect(find.byType(AlertDialog), findsOneWidget);
      sample.addAll(status(selected: other, internet: 'offline'));
      await pump(t);
      expect(find.byType(AlertDialog), findsNothing);
      expect(find.textContaining('无法上网'), findsNothing);
      await t.pumpWidget(const SizedBox.shrink());
    },
  );

  testWidgets(
    'background notice suppresses foreground duplicate, never changes exit',
    (t) async {
      final sample = status();
      await open(t, sample);
      t.binding.handleAppLifecycleStateChanged(AppLifecycleState.inactive);
      sample.addAll(status(internet: 'offline'));
      await pump(t);
      expect(find.byType(AlertDialog), findsNothing);
      sample['notifiedExit'] = exit;
      t.binding.handleAppLifecycleStateChanged(AppLifecycleState.resumed);
      await pump(t);
      expect(find.byType(AlertDialog), findsNothing);
      expect(find.textContaining('出口在线，但无法上网'), findsOneWidget);
      sample.addAll(status(internet: 'offline'));
      await pump(t);
      expect(find.byType(AlertDialog), findsNothing);
      sample.addAll(status());
      await pump(t);
      sample.addAll(status(internet: 'offline', notified: other, purity: true));
      await pump(t);
      expect(find.byType(AlertDialog), findsOneWidget);
      expect(find.textContaining('纯良模式会保留当前出口'), findsWidgets);
      sample.addAll(status(purity: true));
      await pump(t);
      expect(find.byType(AlertDialog), findsNothing);
      expect(find.text('出口上网已恢复'), findsOneWidget);
      await t.pumpWidget(const SizedBox.shrink());
    },
  );

  testWidgets('recovery closes only its own dialog over an open page', (
    t,
  ) async {
    plainLook.value = true;
    addTearDown(() => plainLook.value = false);
    final sample = status();
    await open(t, sample);
    t.view.physicalSize = const Size(320, 568);
    await t.pumpAndSettle();
    await t.tap(find.byType(Plate));
    await t.pumpAndSettle();
    sample.addAll(status(internet: 'offline'));
    await pump(t);
    expect(find.byType(AlertDialog), findsOneWidget);
    sample.addAll(status());
    await pump(t);
    expect(find.byType(AlertDialog), findsNothing);
    expect(find.text('可用出口'), findsOneWidget);
    expect(find.text('出口上网已恢复'), findsOneWidget);
    await t.pumpWidget(const SizedBox.shrink());
  });
}
