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

// Two meter_json snapshots, two seconds apart. The first failure starts
// outside the minute on the second reading, but still counts over five minutes.
const metrics = {
  'version': '68',
  'since': 1798592370,
  'observation': 'online',
  'stateMs': 26000,
  'incidents': 3,
  'recoveries': 2,
  'interrupted': 1,
  'relapses': 1,
  'onlineMs': 86372000,
  'offlineMs': 28000,
  'unknownMs': 10000,
  'checkingMs': 2000,
  'localDownMs': 12000,
  'unreachableMs': 6000,
  'localDrops': 2,
  'peerDrops': 1,
  'observations': 5903,
  'failures': 6,
  'currentMs': 0,
  'longestMs': 20000,
  'recoveredMs': 24000,
  'lastMs': 4000,
  'ageMs': 1000,
  'open': false,
  'persisted': true,
  'score': 46.75,
  'score5m': 84.74,
  'per100h': 12.50,
  'availability': 99.97,
  'recoveryRate': 66.67,
  'coverage': 99.97,
  'downLoss': 31.17,
  'startLoss': 10.39,
  'repeatLoss': 5.19,
  'slowLoss': 6.49,
  'openLoss': 0.00,
  'goodMs': 36000,
  'badMs': 24000,
  'starts': 2,
  'repeats': 1,
  'slowMs': 5000,
  'pendingMs': 0,
  'fiveGoodMs': 272000,
  'fiveBadMs': 28000,
  'fiveStarts': 3,
  'eventMs': 4000,
  'leaseMs': 15000,
  'timeline': '--------------------++++++++++----++++++++++++++++++++++++++',
  'recent':
      '1798678770,4000,3,1,1,1|1798678740,20000,3,0,0,4|1798678580,4000,4,0,0,1',
};

final laterMetrics = {
  ...metrics,
  'stateMs': 28000,
  'onlineMs': 86374000,
  'ageMs': 3000,
  'score': 52.05,
  'downLoss': 30.14,
  'startLoss': 5.48,
  'repeatLoss': 5.48,
  'slowLoss': 6.85,
  'goodMs': 38000,
  'badMs': 22000,
  'starts': 1,
  'timeline': '------------------++++++++++----++++++++++++++++++++++++++++',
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
      expect(find.textContaining('46.75', findRichText: true), findsWidgets);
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
      expect(find.text('−31.17'), findsOneWidget);
      expect(find.text('−10.39'), findsOneWidget);
      expect(find.text('−5.19'), findsOneWidget);
      expect(find.text('−6.49'), findsOneWidget);
      expect(find.textContaining('3 次 · 失败判定 6 次'), findsOneWidget);
      await capture(t, 'mobile-score-details-$platform');
      peer['exitMetrics'] = laterMetrics;
      await pump(t);
      expect(find.textContaining('52.05', findRichText: true), findsWidgets);
      expect(find.text('−31.17'), findsNothing);
      expect(find.text('−30.14'), findsOneWidget);
      final list = find.descendant(
        of: details,
        matching: find.byType(ListView),
      );
      await t.drag(list, const Offset(0, -1080));
      await t.pumpAndSettle();
      expect(find.textContaining('复发 · 自动恢复'), findsOneWidget);
      expect(find.textContaining('重连后正常'), findsOneWidget);
      expect(find.textContaining('直连 · 失败判定 4 次'), findsOneWidget);
      expect(find.textContaining('中继 · 失败判定 1 次'), findsOneWidget);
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
      peer.addAll({
        'internet': 'unknown',
        'exitMetrics': {
          ...metrics,
          'observation': 'unknown',
          'score': null,
          'score5m': null,
          'incidents': 0,
          'timeline': '?',
          'recent': '',
          'goodMs': 0,
          'badMs': 0,
        },
      });
      t.view.physicalSize = const Size(320, 568);
      await pump(t);
      expect(
        find.descendant(of: badge, matching: find.text('—')),
        findsOneWidget,
      );
      expect(t.getRect(badge).overlaps(t.getRect(find.text('发送'))), isFalse);
      await t.drag(badge, const Offset(-480, 700));
      await t.pumpAndSettle();
      final moved = t.getRect(badge);
      expect(moved.left, greaterThanOrEqualTo(0));
      expect(moved.bottom, inInclusiveRange(400, 568));
      peer.addAll({'exitMetrics': metrics, 'internet': 'online'});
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
        expect(find.textContaining('正在寻找出口设备'), findsOneWidget);
        expect(find.byType(AlertDialog), findsNothing);
        await capture(t, 'mobile-exit-search-$plain');
        await t.tap(find.byType(BackButton));
        await t.pumpAndSettle();
        expect(find.text('正在寻找出口'), findsOneWidget);
        expect(find.text('出口 · 正在寻找'), findsOneWidget);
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
      expect(find.text('正在寻找设备'), findsOneWidget);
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
      expect(find.text('正在寻找', findRichText: true), findsWidgets);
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
