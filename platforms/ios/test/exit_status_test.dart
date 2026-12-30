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
  'peers': [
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

Future<void> open(WidgetTester t, Map<String, dynamic> sample) async {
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
  await t.pumpWidget(const RepaintBoundary(key: screen, child: XtrimApp()));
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
  testWidgets('path, exit and internet status follow the active report', (
    t,
  ) async {
    if (Platform.environment['XTRIM_SHOTS'] != null && Platform.isMacOS) {
      await t.runAsync(() async {
        final font = await File(
          '/System/Library/Fonts/STHeiti Light.ttc',
        ).readAsBytes();
        await (FontLoader(
          'Roboto',
        )..addFont(Future.value(ByteData.sublistView(font)))).load();
      });
    }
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
