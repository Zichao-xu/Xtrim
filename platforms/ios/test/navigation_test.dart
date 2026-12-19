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
    t.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('xtrim/mesh'),
      (call) async {
        if (call.method != 'status') fail('Unexpected action: ${call.method}');
        return {
          'state': count > 0 ? 'up' : 'off',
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
      expect(find.byType(Dialog), findsOneWidget);
      await key(t, LogicalKeyboardKey.arrowDown);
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
      await key(t, LogicalKeyboardKey.arrowUp);
      await key(t, LogicalKeyboardKey.enter);
      expect(find.text('自动守护'), findsOneWidget);
      await key(t, LogicalKeyboardKey.escape);
      expect(focused(t, find.byIcon(Icons.settings_outlined)), isTrue);
      await t.pumpWidget(const SizedBox.shrink());
    },
  );

  testWidgets(
    'TV device list scrolls, opens details and returns to the same peer',
    (t) async {
      await launch(t, const Size(960, 540), tv: true, count: 16);
      await key(t, LogicalKeyboardKey.arrowRight);
      for (int i = 1; i <= 16; i++) {
        expect(focused(t, find.text('设备 $i')), isTrue, reason: 'device $i');
        expect(t.getCenter(find.text('设备 $i')).dy, inInclusiveRange(27, 513));
        if (i < 16) await key(t, LogicalKeyboardKey.arrowDown);
      }
      await key(t, LogicalKeyboardKey.gameButtonA);
      expect(find.text('网络地址'), findsOneWidget);
      for (final label in ['设为出口节点并重连', '开启纯良并重连', '复制地址']) {
        await key(t, LogicalKeyboardKey.arrowDown);
        expect(focused(t, find.text(label)), isTrue, reason: label);
      }
      await key(t, LogicalKeyboardKey.gameButtonB);
      expect(focused(t, find.text('设备 16')), isTrue);
      await key(t, LogicalKeyboardKey.arrowLeft);
      expect(focused(t, find.text('断开连接')), isTrue);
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
      expect(find.byType(Dialog), findsOneWidget);
      await press('down');
      expect(
        t.widget<EditableText>(find.byType(EditableText)).focusNode.hasFocus,
        isTrue,
      );
      await press('back');
      expect(find.byType(Dialog), findsNothing);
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
        final status = t.getRect(find.byType(LinkStage));
        final devices = t.getRect(find.text('网络设备'));
        expect(
          size.width > size.height
              ? status.right < devices.left
              : status.bottom < devices.top,
          isTrue,
        );
        await t.tap(find.byTooltip('设置'));
        await t.pumpAndSettle();
        expect(t.getSize(find.byType(SwitchListTile)).width, lessThan(600));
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
    'TV settings can be edited and cancelled without touching the screen',
    (t) async {
      await launch(t, const Size(960, 540), tv: true, count: 2);
      for (int i = 0; i < 3; ++i) {
        await key(t, LogicalKeyboardKey.arrowUp);
      }
      expect(focused(t, find.byIcon(Icons.settings_outlined)), isTrue);
      await key(t, LogicalKeyboardKey.select);
      await key(t, LogicalKeyboardKey.gameButtonA);
      expect(
        t.widget<SwitchListTile>(find.byType(SwitchListTile)).value,
        isTrue,
      );
      await key(t, LogicalKeyboardKey.arrowDown);
      expect(
        t.widget<EditableText>(find.byType(EditableText)).focusNode.hasFocus,
        isTrue,
      );
      await t.enterText(find.byType(TextField), 'Lab');
      await t.testTextInput.receiveAction(TextInputAction.next);
      await t.pumpAndSettle();
      expect(focused(t, find.text('保存')), isTrue);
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
    expect(find.byType(Dialog), findsOneWidget);
    await t.pumpWidget(const SizedBox.shrink());
  });
  testWidgets(
    'TV keeps a visible initial selection after the window gains width',
    (t) async {
      await launch(t, const Size(650, 540), tv: true);
      void expectRing() {
        final surface = find
            .descendant(
              of: find.byType(ElevatedButton),
              matching: find.byType(Material),
            )
            .first;
        expect(
          (t.widget<Material>(surface).shape as OutlinedBorder).side.width,
          greaterThan(1),
        );
      }

      expectRing();
      t.view.physicalSize = const Size(960, 540);
      await t.pumpAndSettle();
      expectRing();
      await t.pumpWidget(const SizedBox.shrink());
    },
  );
}
