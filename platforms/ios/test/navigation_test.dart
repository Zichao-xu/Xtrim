// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'package:xtrim_ui/frame.dart';
import 'package:axis/main.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  Future<void> launch(
    WidgetTester t,
    Size size, {
    bool tv = false,
    int count = 0,
  }) async {
    t.view.devicePixelRatio = 1;
    t.view.physicalSize = size;
    addTearDown(t.view.reset);
    var guard = false;
    t.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('xtrim/mesh'),
      (call) async {
        if (call.method == 'guard') {
          guard = call.arguments['enabled'];
          return null;
        }
        if (call.method != 'status') fail('Unexpected action: ${call.method}');
        return {
          'state': count > 0 ? 'up' : 'off',
          'guard': guard,
          if (count > 0) 'ip': '192.0.2.1',
          'peers': [
            for (var i = 1; i <= count; ++i)
              {
                'ip': '192.0.2.${i + 1}',
                'name': '设备 $i',
                'active': true,
                'rtt': 10,
                'exitId': 'node-$i',
              },
          ],
        };
      },
    );
    await t.pumpWidget(XtrimApp(tv: tv));
    await t.pumpAndSettle();
  }

  Future<void> key(WidgetTester t, LogicalKeyboardKey k) async {
    await t.sendKeyEvent(k);
    await t.pumpAndSettle();
  }

  bool focused(WidgetTester t, Finder target) =>
      Focus.of(t.element(target)).hasFocus;

  testWidgets(
    'TV opens invitation, traverses editor and cancels with gamepad',
    (t) async {
      await launch(t, const Size(960, 540), tv: true);
      expect(focused(t, find.text('加入网络')), isTrue);
      await key(t, LogicalKeyboardKey.select);
      expect(focused(t, find.text('加入并连接')), isTrue);
      await key(t, LogicalKeyboardKey.arrowUp);
      expect(
        t.widget<EditableText>(find.byType(EditableText)).focusNode.hasFocus,
        isTrue,
      );
      await key(t, LogicalKeyboardKey.arrowDown);
      expect(focused(t, find.text('加入并连接')), isTrue);
      await key(t, LogicalKeyboardKey.gameButtonA);
      expect(find.text('请输入完整的 Xtrim 网络邀请'), findsOneWidget);
      await key(t, LogicalKeyboardKey.gameButtonB);
      expect(focused(t, find.text('加入网络')), isTrue);
      await key(t, LogicalKeyboardKey.arrowUp);
      await key(t, LogicalKeyboardKey.enter);
      expect(find.text('自动守护'), findsOneWidget);
      await key(t, LogicalKeyboardKey.escape);
      expect(focused(t, find.byIcon(Icons.settings_outlined)), isTrue);
      await t.pumpWidget(const SizedBox.shrink());
    },
  );

  testWidgets('TV keeps a cursor while it connects', (t) async {
    await launch(t, const Size(960, 540), tv: true);
    var state = 'off';
    t.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('xtrim/mesh'),
      (call) async {
        if (call.method == 'start') state = 'starting';
        return {'state': state, 'saved': true, 'ip': '192.0.2.1'};
      },
    );
    Future<void> poll() async {
      for (var i = 0; i < 15; i++) {
        await t.pump(const Duration(milliseconds: 100));
      }
    }

    // The cursor has to be seen, not only to be there.
    void lit(String label) {
      expect(focused(t, find.text(label)), isTrue);
      final surface = find
          .descendant(
            of: find.byType(FilledButton),
            matching: find.byType(Material),
          )
          .first;
      expect(
        t.widget<Material>(surface).color,
        Theme.of(t.element(surface)).colorScheme.onSurface,
        reason: label,
      );
    }

    await poll();
    lit('连接网络');
    await t.sendKeyEvent(LogicalKeyboardKey.select);
    await poll();
    lit('断开连接');
    state = 'up';
    await poll();
    lit('出口节点');
    await t.pumpWidget(const SizedBox.shrink());
  });

  testWidgets(
    'TV device list scrolls, opens details and returns to the same peer',
    (t) async {
      await launch(t, const Size(960, 540), tv: true, count: 16);
      await key(t, LogicalKeyboardKey.arrowDown);
      await key(t, LogicalKeyboardKey.arrowDown);
      for (int i = 1; i <= 16; i++) {
        expect(focused(t, find.text('设备 $i')), isTrue, reason: 'device $i');
        expect(t.getCenter(find.text('设备 $i')).dy, inInclusiveRange(27, 513));
        if (i < 16) await key(t, LogicalKeyboardKey.arrowDown);
      }
      await key(t, LogicalKeyboardKey.gameButtonA);
      expect(find.text('网络地址'), findsOneWidget);
      for (final label in ['设为出口节点并重连', '开启纯良并重连']) {
        await key(t, LogicalKeyboardKey.arrowDown);
        expect(focused(t, find.text(label).last), isTrue, reason: label);
      }
      await key(t, LogicalKeyboardKey.gameButtonB);
      expect(focused(t, find.text('设备 16')), isTrue);
      await key(t, LogicalKeyboardKey.arrowLeft);
      expect(
        primaryFocus!.context!.findAncestorWidgetOfExactType<Switch>(),
        isNotNull,
      );
      await t.pumpWidget(const SizedBox.shrink());
    },
  );

  testWidgets(
    'iPad controller channel operates the focused control and back',
    (t) async {
      await launch(t, const Size(1194, 834));
      Future<void> press(String button) async {
        await t.binding.defaultBinaryMessenger.handlePlatformMessage(
          'xtrim/controller',
          const StringCodec().encodeMessage(button),
          null,
        );
        await t.pumpAndSettle();
      }

      await press('select');
      await press('down');
      await press('select');
      expect(find.text('加入并连接'), findsOneWidget);
      await press('up');
      expect(
        t.widget<EditableText>(find.byType(EditableText)).focusNode.hasFocus,
        isTrue,
      );
      await press('back');
      expect(find.text('加入并连接'), findsNothing);
      await t.pumpWidget(const SizedBox.shrink());
    },
    variant: TargetPlatformVariant.only(TargetPlatform.iOS),
  );

  testWidgets(
    'Tablet rotation and split view keep device and settings accessible',
    (t) async {
      await launch(t, const Size(1024, 768), count: 2);
      for (final size in const [
        Size(1024, 768),
        Size(768, 1024),
        Size(390, 768),
        Size(1280, 800),
      ]) {
        t.view.physicalSize = size;
        await t.pumpAndSettle();
        expect(
          t.getRect(find.byType(Switch)).bottom,
          lessThan(t.getRect(find.text('网络设备')).top),
        );
        expect(
          find.text('网络地址'),
          size.width > size.height ? findsOneWidget : findsNothing,
        );
        await t.tap(find.byTooltip('设置'));
        await t.pumpAndSettle();
        await t.tap(find.text('自动守护'));
        await t.pumpAndSettle();
        await t.tap(find.byType(BackButton));
        await t.pumpAndSettle();
        await t.tap(find.byType(BackButton));
        await t.pumpAndSettle();
      }
      await t.pumpWidget(const SizedBox.shrink());
    },
    variant: const TargetPlatformVariant({
      TargetPlatform.android,
      TargetPlatform.iOS,
    }),
  );
  testWidgets(
    'Tablet keeps selection through rotation and back returns to the list',
    (t) async {
      await launch(t, const Size(1024, 768), count: 2);
      await t.tap(find.text('设备 2'));
      await t.pumpAndSettle();
      expect(find.text('网络地址'), findsOneWidget);
      expect(find.text('设备 1'), findsOneWidget);
      expect(find.byType(BackButton), findsNothing);
      await t.tap(find.text('设备 1'));
      await t.pumpAndSettle();
      expect(find.text('192.0.2.2'), findsNWidgets(2));
      t.view.physicalSize = const Size(390, 768);
      await t.pumpAndSettle();
      expect(find.text('设备 1'), findsOneWidget);
      await t.binding.handlePopRoute();
      await t.pumpAndSettle();
      expect(find.text('网络设备'), findsOneWidget);
      expect(find.text('网络地址'), findsNothing);
      await t.pumpWidget(const SizedBox.shrink());
    },
    variant: const TargetPlatformVariant({
      TargetPlatform.android,
      TargetPlatform.iOS,
    }),
  );

  testWidgets('TV can open and dismiss the exit picker with the remote', (
    t,
  ) async {
    await launch(t, const Size(960, 540), tv: true, count: 2);
    for (var i = 0; i < 3 && !focused(t, find.text('出口节点')); i++) {
      await key(t, LogicalKeyboardKey.arrowDown);
    }
    expect(focused(t, find.text('出口节点')), isTrue);
    await key(t, LogicalKeyboardKey.select);
    expect(find.text('可用出口'), findsOneWidget);
    await key(t, LogicalKeyboardKey.arrowDown);
    expect(focused(t, find.text('设备 1').last), isTrue);
    await key(t, LogicalKeyboardKey.gameButtonB);
    expect(focused(t, find.text('出口节点')), isTrue);
    await t.pumpWidget(const SizedBox.shrink());
  });

  testWidgets('TV highlights only the row under the remote cursor', (t) async {
    await launch(t, const Size(960, 540), tv: true, count: 2);
    Color? nameColor(int row) =>
        t.widget<Text>(find.text('设备 $row')).style?.color;
    final normal = nameColor(1);
    await key(t, LogicalKeyboardKey.arrowDown);
    await key(t, LogicalKeyboardKey.arrowDown);
    final selected = nameColor(1);
    expect(selected, isNot(normal));
    expect(nameColor(2), normal);
    await key(t, LogicalKeyboardKey.arrowDown);
    expect(nameColor(1), normal);
    expect(nameColor(2), selected);
    await t.pumpWidget(const SizedBox.shrink());
  });

  testWidgets(
    'TV settings can be edited and cancelled without touching the screen',
    (t) async {
      await launch(t, const Size(960, 540), tv: true, count: 2);
      await key(t, LogicalKeyboardKey.arrowUp);
      await key(t, LogicalKeyboardKey.arrowRight);
      expect(focused(t, find.byIcon(Icons.settings_outlined)), isTrue);
      await key(t, LogicalKeyboardKey.select);
      expect(focused(t, find.text('自动守护')), isTrue);
      await key(t, LogicalKeyboardKey.select);
      await key(t, LogicalKeyboardKey.gameButtonA);
      expect(t.widget<Choice>(find.byType(Choice)).value, isTrue);
      expect(focused(t, find.text('自动守护').last), isTrue);
      await key(t, LogicalKeyboardKey.arrowDown);
      expect(
        t.widget<EditableText>(find.byType(EditableText)).focusNode.hasFocus,
        isTrue,
      );
      await t.enterText(find.byType(TextField), 'Lab');
      await key(t, LogicalKeyboardKey.arrowUp);
      expect(focused(t, find.text('自动守护').last), isTrue);
      await key(t, LogicalKeyboardKey.gameButtonB);
      await key(t, LogicalKeyboardKey.gameButtonB);
      expect(find.text('自动守护'), findsNothing);
      await t.pumpWidget(const SizedBox.shrink());
    },
  );

  testWidgets('Held OK does not immediately dismiss a new dialog', (t) async {
    await launch(t, const Size(960, 540), tv: true);
    await t.sendKeyDownEvent(LogicalKeyboardKey.select);
    await t.pumpAndSettle();
    await t.sendKeyRepeatEvent(LogicalKeyboardKey.select);
    await t.sendKeyUpEvent(LogicalKeyboardKey.select);
    await t.pumpAndSettle();
    expect(find.text('加入并连接'), findsOneWidget);
    expect(find.text('请输入完整的 Xtrim 网络邀请'), findsNothing);
    await t.pumpWidget(const SizedBox.shrink());
  });
  testWidgets(
    'TV keeps a visible initial selection after the window gains width',
    (t) async {
      await launch(t, const Size(650, 540), tv: true);
      void expectCursor() {
        final surface = find
            .descendant(
              of: find.byType(FilledButton),
              matching: find.byType(Material),
            )
            .first;
        expect(
          t.widget<Material>(surface).color,
          Theme.of(t.element(surface)).colorScheme.onSurface,
        );
      }

      expectCursor();
      t.view.physicalSize = const Size(960, 540);
      await t.pumpAndSettle();
      expectCursor();
      await t.pumpWidget(const SizedBox.shrink());
    },
  );
}
