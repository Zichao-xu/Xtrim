import 'package:flutter/services.dart';
import 'package:axis/main.dart';
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  testWidgets('Android consent denial keeps the join action available', (
    tester,
  ) async {
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('xtrim/mesh'),
      (call) async {
        if (call.method == 'start') {
          throw PlatformException(code: 'androidPermission');
        }
        return {'state': 'off', 'saved': false};
      },
    );
    await tester.pumpWidget(const XtrimApp());
    await tester.pumpAndSettle();
    await tester.tap(find.text('加入网络'));
    await tester.pumpAndSettle();
    await tester.enterText(find.byType(TextField), '4158493600');
    await tester.tap(find.text('加入并连接'));
    await tester.pumpAndSettle();
    await tester.pump(const Duration(seconds: 1));
    expect(find.textContaining('未获 VPN 授权'), findsOneWidget);
    expect(find.textContaining('签名'), findsNothing);
    await tester.tap(find.text('加入网络'));
    await tester.pumpAndSettle();
    expect(
      tester.widget<TextField>(find.byType(TextField)).obscureText,
      isTrue,
    );
    expect(
      tester.widget<EditableText>(find.byType(EditableText)).controller.text,
      isEmpty,
    );
    await tester.pumpWidget(const SizedBox.shrink());
  });
  testWidgets('signed exit selection, revocation and clearing', (tester) async {
    tester.view.devicePixelRatio = 1;
    tester.view.physicalSize = const Size(320, 568);
    addTearDown(tester.view.reset);
    void checkExitButton() {
      final button = find.widgetWithText(OutlinedButton, '停用出口并重新连接');
      expect(tester.getSize(button), const Size(276, 48));
      expect(
        tester.widget<OutlinedButton>(button).style!.shape!.resolve({}),
        cut,
      );
    }

    final id = 'a' * 64;
    var selected = '';
    var allowed = true;
    var connected = true;
    final actions = <String>[];
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('xtrim/mesh'),
      (call) async {
        if (call.method == 'status') {
          return {
            'state': connected ? 'up' : 'off',
            'saved': true,
            'selected': selected,
            if (connected) 'ip': '192.0.2.1',
            if (connected)
              'peers': [
                {
                  'name': 'Gateway',
                  'ip': '192.0.2.2',
                  'active': true,
                  if (allowed) 'exitId': id,
                },
                {
                  'name': 'Offline',
                  'ip': '192.0.2.3',
                  'exitId': 'b' * 64,
                  'active': false,
                },
              ],
          };
        }
        actions.add(call.method);
        connected = call.method == 'start';
        if (connected) selected = call.arguments['selected'];
        return null;
      },
    );
    await tester.pumpWidget(const XtrimApp());
    Future<void> tap(String label) async {
      await tester.pumpAndSettle();
      final target = label == '出口节点'
          ? find.text(label).first
          : find.text(label).last;
      await tester.ensureVisible(target);
      await tester.pumpAndSettle();
      await tester.tap(target);
      await tester.pumpAndSettle();
    }

    Future<void> poll() async {
      await tester.pump(const Duration(seconds: 1));
      await tester.pumpAndSettle();
    }

    await tap('出口节点');
    final offline = find.widgetWithText(ListTile, 'Offline');
    expect(tester.widget<ListTile>(offline).enabled, isFalse);
    await tap('Gateway');
    await poll();
    await poll();
    expect(selected, id);
    await tap('出口节点');
    await tap('不使用出口');
    await poll();
    await poll();
    expect(selected, '');
    expect(actions, ['stop', 'start', 'stop', 'start']);
    actions.clear();
    await tap('Gateway');
    await tap('设为出口节点并重连');
    await poll();
    await poll();
    expect(selected, id);
    expect(find.textContaining('系统 DNS 经 Gateway'), findsOneWidget);
    await tap('Gateway');
    checkExitButton();
    await tester.tap(find.byType(BackButton));
    await tester.pumpAndSettle();
    allowed = false;
    await poll();
    expect(find.textContaining('出口授权已失效'), findsOneWidget);
    await tap('出口节点');
    await tap('不使用出口');
    await poll();
    await poll();
    expect(selected, '');
    expect(actions, ['stop', 'start', 'stop', 'start']);
    await tap('Gateway');
    expect(find.text('设为出口节点并重连'), findsNothing);
    await tester.pumpWidget(const SizedBox.shrink());
  });

  testWidgets(
    'VPN without a report never implies zero members or an offline peer',
    (tester) async {
      tester.view.devicePixelRatio = 1;
      tester.view.physicalSize = const Size(320, 568);
      addTearDown(tester.view.reset);
      var reply = <String, dynamic>{'state': 'up', 'saved': false};
      tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
        const MethodChannel('xtrim/mesh'),
        (call) async => reply,
      );
      await tester.pumpWidget(const XtrimApp());
      await tester.pumpAndSettle();
      expect(find.text('VPN 已启动'), findsOneWidget);
      expect(find.text('0 / 0 在线'), findsNothing);
      expect(find.text('等待对端'), findsNothing);
      reply = {
        'state': 'up',
        'saved': true,
        'ip': '192.0.2.2',
        'peers': [
          {'ip': '192.0.2.1', 'name': 'Mac', 'active': true},
        ],
      };
      await tester.pump(const Duration(seconds: 1));
      await tester.pumpAndSettle();
      expect(
        find.descendant(of: find.byType(LinkStage), matching: find.text('已连接')),
        findsOneWidget,
      );
      expect(find.text('1 / 1 在线'), findsOneWidget);
      reply = {'state': 'up', 'saved': true, 'reconnect': true};
      await tester.pump(const Duration(seconds: 1));
      await tester.pumpAndSettle();
      expect(find.text('状态同步中'), findsOneWidget);
      expect(find.text('已连接'), findsNothing);
      await tester.pumpWidget(const SizedBox.shrink());
    },
  );

  for (final mode in Brightness.values) {
    for (final (size, top, showMark) in const [
      (Size(320, 568), 20.0, false),
      (Size(375, 812), 44.0, false),
      (Size(390, 844), 47.0, false),
      (Size(414, 896), 48.0, false),
      (Size(393, 852), 59.0, true),
      (Size(430, 932), 59.0, true),
      (Size(402, 874), 62.0, true),
      (Size(440, 956), 62.0, true),
      (Size(420, 912), 68.0, true),
      (Size(852, 393), 0.0, false),
    ]) {
      testWidgets(
        'Dashboard and settings $mode at $size',
        (tester) async {
          tester.platformDispatcher.platformBrightnessTestValue = mode;
          addTearDown(
            tester.platformDispatcher.clearPlatformBrightnessTestValue,
          );
          tester.view.devicePixelRatio = 1;
          tester.view.physicalSize = size;
          tester.view.viewPadding = FakeViewPadding(top: top);
          tester.view.padding = FakeViewPadding(top: top);
          addTearDown(tester.view.reset);
          bool connected = true;
          tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
            const MethodChannel('xtrim/mesh'),
            (call) async {
              if (call.method == 'stop') connected = false;
              if (call.method == 'start') {
                expect(call.arguments, isNull);
                connected = true;
              }
              if (call.method != 'status') return null;
              if (!connected) return {'state': 'off', 'saved': true};
              return {
                'state': 'up',
                'saved': true,
                'ip': '192.0.2.1',
                'peers': [
                  for (final i in [2, 3, 4, 5])
                    {
                      'name': i == 3 ? '家庭存储' : '设备 $i',
                      'ip': '192.0.2.$i',
                      'active': i != 5,
                      'rtt': i == 3 ? 24 : null,
                    },
                ],
              };
            },
          );
          String? clipboard;
          tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
            SystemChannels.platform,
            (call) async {
              if (call.method == 'Clipboard.setData') {
                clipboard = call.arguments['text'];
              }
              return null;
            },
          );
          addTearDown(tester.view.reset);
          await tester.pumpWidget(const XtrimApp());
          await tester.pumpAndSettle();
          Future<void> tap(String label) async {
            final button = find.text(label).last;
            await tester.ensureVisible(button);
            await tester.pumpAndSettle();
            await tester.tap(button);
            await tester.pump(const Duration(seconds: 1));
            await tester.pumpAndSettle();
          }

          expect(find.bySemanticsLabel('Xtrim'), findsOneWidget);
          expect(
            find.image(AssetImage('assets/brand-${mode.name}.png')),
            findsOneWidget,
          );
          final wordmark = find.byWidgetPredicate(
            (w) =>
                w is Image &&
                w.image == const AssetImage('assets/XtrimWordmark.png'),
          );
          if (showMark &&
              Theme.of(tester.element(find.byType(Scaffold).first)).platform ==
                  TargetPlatform.iOS) {
            final rect = tester.getRect(wordmark);
            expect(rect.center.dx, moreOrLessEquals(size.width / 2));
            expect(rect.bottom, lessThan(top));
            expect(rect.width, lessThan(100));
          } else {
            expect(wordmark, findsNothing);
          }
          expect(
            tester.getRect(find.byTooltip('设置')).top,
            greaterThanOrEqualTo(top),
          );
          expect(find.text('3 / 4 在线'), findsOneWidget);
          final stage = find.byType(LinkStage);
          void checkDisconnected() {
            final action = find.byType(ElevatedButton);
            expect(tester.getSize(action).height, greaterThanOrEqualTo(56));
            final style = tester.widget<ElevatedButton>(action).style!;
            expect(
              style.backgroundColor!.resolve({})!.a,
              inExclusiveRange(0, 1),
            );
            expect(style.elevation!.resolve({}), greaterThan(0));
            final text = tester.getRect(find.text('未连接').first);
            final graphic = tester.getRect(stage);
            expect(tester.getSize(action).width, graphic.width);
            expect(tester.getRect(action).top, greaterThan(text.bottom));
            expect(graphic.contains(text.center), isTrue);
          }

          final disconnect = find.byType(OutlinedButton);
          expect(tester.getSize(disconnect).height, greaterThanOrEqualTo(44));
          expect(
            tester.getRect(stage).contains(tester.getCenter(disconnect)),
            isTrue,
          );
          expect(
            tester
                .getRect(stage)
                .contains(tester.getCenter(find.text('已连接').first)),
            isTrue,
          );
          expect(
            tester.getRect(find.text('出口节点')).bottom,
            lessThan(tester.getRect(find.text('网络设备')).top),
          );
          final canvas = find.descendant(
            of: stage,
            matching: find.byWidgetPredicate(
              (w) => w is CustomPaint && w.painter is LinkProjection,
            ),
          );
          LinkProjection projection() =>
              tester.widget<CustomPaint>(canvas).painter! as LinkProjection;
          final bounds = tester.getRect(canvas);
          expect(bounds.width, greaterThan(tester.getSize(stage).width));
          final gesture = await tester.startGesture(
            bounds.centerRight - const Offset(80, 0),
          );
          await gesture.moveBy(const Offset(30, 0));
          await gesture.moveBy(const Offset(50, 0));
          await tester.pumpAndSettle();
          expect(projection().tilt, greaterThan(0));
          await gesture.up();
          await tester.pumpAndSettle();
          expect(projection().tilt, 0);
          await tap('断开连接');
          for (final label in ['—', '接收', '网络设备', '出口节点', '已断开']) {
            expect(find.text(label), findsNothing);
          }
          expect(projection().level, 0);
          checkDisconnected();
          await tap('连接网络');
          await tap('家庭存储');
          expect(find.text('24 毫秒'), findsOneWidget);
          await tap('复制地址');
          expect(clipboard, '192.0.2.3');
          expect(find.text('已复制地址'), findsOneWidget);
          await tester.pump(const Duration(seconds: 5));
          await tester.pumpAndSettle();
          await tester.drag(find.byType(ListView), Offset(0, size.height));
          await tester.pumpAndSettle();
          await tester.tap(find.byTooltip('设置'));
          await tester.pumpAndSettle();
          await tap('自动守护');
          expect(find.text('受信任的 Wi-Fi'), findsOneWidget);
          await tester.tap(find.byType(BackButton));
          await tester.pumpAndSettle();
          await tap('网络信息');
          expect(find.text('本机地址'), findsOneWidget);
          await tester.tap(find.byTooltip('关闭').last);
          await tester.pumpAndSettle();
          await tester.pumpWidget(const SizedBox.shrink());
        },
        variant: const TargetPlatformVariant({
          TargetPlatform.android,
          TargetPlatform.iOS,
        }),
      );
    }
  }
  testWidgets('First join waits for authenticated data', (tester) async {
    String? invitation;
    const ticket = '4158493600';
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('xtrim/mesh'),
      (call) async {
        if (call.method == 'start') {
          invitation = call.arguments;
          return null;
        }
        return invitation == null
            ? {'state': 'off', 'saved': false}
            : {'state': 'up', 'saved': true, 'ip': '192.0.2.2', 'peers': []};
      },
    );
    await tester.pumpWidget(const XtrimApp());
    await tester.pumpAndSettle();
    await tester.tap(find.text('加入网络'));
    await tester.pumpAndSettle();
    await tester.enterText(find.byType(TextField), 'bad');
    await tester.tap(find.text('加入并连接'));
    await tester.pumpAndSettle();
    expect(find.text('请输入完整的 Xtrim 网络邀请'), findsOneWidget);
    expect(invitation, isNull);
    await tester.enterText(find.byType(TextField), ticket);
    await tester.tap(find.text('加入并连接'));
    await tester.pumpAndSettle();
    await tester.pump(const Duration(seconds: 1));
    await tester.pumpAndSettle();
    expect(invitation, ticket);
    expect(find.text('等待对端'), findsOneWidget);
    expect(find.text('已连接'), findsNothing);
    await tester.pumpWidget(const SizedBox.shrink());
  });
}
