// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'package:xtrim_ui/frame.dart';
import 'package:axis/main.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  testWidgets('automatic guard edits and restores manual control', (
    tester,
  ) async {
    tester.view.devicePixelRatio = 1;
    tester.view.physicalSize = const Size(320, 568);
    addTearDown(tester.view.reset);
    var enabled = false;
    var names = <String>[];
    var connected = true;
    var fail = true;
    var inactive = false;
    final actions = <String>[];
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('xtrim/mesh'),
      (call) async {
        if (call.method == 'status') {
          return {
            'state': connected ? 'up' : 'off',
            'saved': true,
            'guard': enabled,
            'guardInactive': inactive,
            'trusted': names,
            'ip': connected ? '192.0.2.1' : '',
          };
        }
        actions.add(call.method);
        if (call.method == 'guard') {
          if (fail) throw PlatformException(code: 'guard');
          enabled = call.arguments['enabled'];
          names = List<String>.from(call.arguments['trusted']);
        }
        return null;
      },
    );
    await tester.pumpWidget(const XtrimApp());
    await tester.pumpAndSettle();
    Future<void> tap(String label) async {
      final target = find.text(label).last;
      await tester.ensureVisible(target);
      await tester.pumpAndSettle();
      await tester.tap(target);
      await tester.pumpAndSettle();
    }

    await tester.tap(find.byTooltip('设置'));
    await tester.pumpAndSettle();
    bool shown() => tester.widget<Choice>(find.byType(Choice).last).value;
    Future<void> add(String name) async {
      await tester.enterText(find.byType(TextField), name);
      await tester.tap(find.byTooltip('添加'));
      await tester.pumpAndSettle();
    }

    await tap('自动守护');
    // Refused: the switch stays off and says why.
    await tap('自动守护');
    expect(find.textContaining('守护设置未保存'), findsOneWidget);
    expect(shown(), isFalse);
    fail = false;
    await tap('自动守护');
    expect(enabled, isTrue);
    expect(shown(), isTrue);
    await add('家' * 11);
    expect(names, isEmpty);
    fail = true;
    await add('Studio');
    expect(names, isEmpty);
    expect(find.text('Studio'), findsOneWidget); // Kept for another try.
    fail = false;
    await add('Studio');
    expect(names, ['Studio']);
    expect(actions, List.filled(4, 'guard'));
    // Leaving right after a change keeps it.
    await tester.tap(find.byType(BackButton).last);
    await tester.pumpAndSettle();
    expect(find.text('已开启'), findsOneWidget);
    await tester.tap(find.byType(BackButton).last);
    await tester.pumpAndSettle();
    connected = false;
    await tester.pump(const Duration(seconds: 1));
    await tester.pumpAndSettle();
    expect(find.textContaining('连接已中断'), findsNothing);
    // Off by rule must not look like a failure; without a rule it must.
    expect(find.text('守护待命'), findsOneWidget);
    expect(find.text('未连接'), findsNothing);
    final kept = names;
    names = [];
    await tester.pump(const Duration(seconds: 1));
    await tester.pumpAndSettle();
    expect(find.text('未连接'), findsOneWidget);
    names = kept;
    inactive = true;
    await tester.pump(const Duration(seconds: 1));
    await tester.pumpAndSettle();
    expect(find.text('检查守护设置'), findsOneWidget);
    expect(find.textContaining('自动守护未运行'), findsOneWidget);
    expect(find.text('守护待命'), findsNothing);
    inactive = false;
    await tester.pump(const Duration(seconds: 1));
    await tester.pumpAndSettle();
    await tap('守护设置');
    expect(find.text('Studio'), findsOneWidget);
    await tester.tap(find.byTooltip('移除'));
    await tester.pumpAndSettle();
    expect(names, isEmpty);
    expect(enabled, isTrue);
    await tap('自动守护');
    expect(enabled, isFalse);
    await tester.tap(find.byType(BackButton).last);
    await tester.pumpAndSettle();
    await tap('连接网络');
    expect(actions, [...List.filled(6, 'guard'), 'start']);
    await tester.pumpWidget(const SizedBox.shrink());
  });
}
