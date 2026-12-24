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
    await tap('自动守护');
    await tap('自动守护');
    await tester.enterText(find.byType(TextField), '家' * 11);
    await tap('保存');
    expect(actions, isEmpty);
    await tester.enterText(find.byType(TextField), 'Studio');
    await tap('保存');
    expect(find.textContaining('守护设置未保存'), findsOneWidget);
    fail = false;
    await tap('保存');
    expect(enabled, isTrue);
    expect(names, ['Studio']);
    connected = false;
    await tester.pump(const Duration(seconds: 1));
    await tester.pumpAndSettle();
    expect(find.textContaining('连接已中断'), findsNothing);
    inactive = true;
    await tester.pump(const Duration(seconds: 1));
    await tester.pumpAndSettle();
    expect(find.text('检查守护设置'), findsOneWidget);
    expect(find.textContaining('自动守护未运行'), findsOneWidget);
    inactive = false;
    await tester.pump(const Duration(seconds: 1));
    await tester.pumpAndSettle();
    await tap('自动守护中');
    expect(find.text('Studio'), findsOneWidget);
    await tester.tap(find.byTooltip('移除'));
    await tester.pumpAndSettle();
    await tap('自动守护');
    await tap('保存');
    expect(enabled, isFalse);
    expect(names, isEmpty);
    await tap('连接网络');
    expect(actions, ['guard', 'guard', 'guard', 'start']);
    await tester.pumpWidget(const SizedBox.shrink());
  });
}
