// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'package:axis/main.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  testWidgets('Purity pins the exit and never assumes a saved policy is live', (
    tester,
  ) async {
    tester.view.devicePixelRatio = 1;
    tester.view.physicalSize = const Size(320, 568);
    addTearDown(tester.view.reset);
    final id = 'b' * 64;
    var connected = true, purity = false, strict = true, report = true;
    var active = true, authorized = true;
    final actions = <String>[];
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('xtrim/mesh'),
      (call) async {
        if (call.method == 'status') {
          return {
            'state': connected ? 'up' : 'off',
            'saved': true,
            'guard': purity && strict,
            'purity': purity,
            'strict': purity && strict,
            'selected': purity ? id : '',
            if (connected && report) ...{
              'ip': '192.0.2.1',
              'peers': [
                {
                  'name': 'Gateway',
                  'ip': '192.0.2.2',
                  'active': active,
                  if (authorized) 'exitId': id,
                },
              ],
            },
          };
        }
        actions.add(call.method);
        if (call.method == 'start') {
          expect(call.arguments, {'selected': id, 'purity': true});
          connected = purity = true;
        } else if (call.method == 'endPurity') {
          connected = purity = false;
        } else {
          connected = false;
        }
        return null;
      },
    );
    Future<void> tap(String text) async {
      final label = find.text(text).last;
      await tester.ensureVisible(label);
      await tester.pumpAndSettle();
      await tester.tap(label);
      await tester.pumpAndSettle();
    }

    Future<void> poll() async {
      await tester.pump(const Duration(seconds: 1));
      await tester.pumpAndSettle();
    }

    await tester.pumpWidget(const XtrimApp());
    await tester.pumpAndSettle();
    await tap('Gateway');
    await tap('开启纯良并重连');
    await poll();
    await poll();
    expect(actions, ['stop', 'start']);
    expect(find.textContaining('国内外 IPv4 和系统 DNS 经 Gateway'), findsOneWidget);
    await tap('Gateway');
    expect(find.text('停用出口并重新连接'), findsNothing);
    await tester.tap(find.byType(BackButton));
    await tester.pumpAndSettle();
    active = false;
    await poll();
    expect(find.textContaining('等待出口恢复'), findsOneWidget);
    authorized = false;
    await poll();
    expect(find.textContaining('出口授权已失效'), findsOneWidget);
    report = false;
    await poll();
    expect(find.textContaining('等待纯良隧道确认'), findsOneWidget);
    connected = false;
    await poll();
    expect(find.textContaining('纯良尚未连接'), findsOneWidget);
    strict = false;
    await poll();
    expect(find.textContaining('纯良设置未生效'), findsOneWidget);
    await tap('纯良设置');
    await tap('退出纯良并断开');
    await poll();
    expect(actions, ['stop', 'start', 'endPurity']);
    expect(find.text('连接网络'), findsOneWidget);
    await tester.pumpWidget(const SizedBox.shrink());
  });
}
