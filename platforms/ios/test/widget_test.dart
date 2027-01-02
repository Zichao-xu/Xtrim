// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'package:flutter/services.dart';
import 'package:xtrim_ui/frame.dart';
import 'package:xtrim_ui/look.dart';
import 'package:xtrim_ui/stage.dart';
import 'package:axis/main.dart';
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  test('rates use the same eight steps as Xtrim Pro', () {
    // KB/s; Pro counts bytes: nothing up to 100 B/s, full at 10 MB/s.
    expect([null, 0.0, .1, .2, 8.7, 17.3, 562.7, 1e4, 1e6].map(level), [
      0, 0, 0, 1, 4, 4, 7, 8, 8, //
    ]);
  });
  for (final tv in [false, true]) {
    testWidgets('source is available before joining a network (TV $tv)', (tester) async {
      tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
        const MethodChannel('xtrim/mesh'),
        (call) async => {'state': 'off', 'saved': false},
      );
      await tester.pumpWidget(XtrimApp(tv: tv));
      await tester.pumpAndSettle();
      await tester.tap(find.byTooltip('设置'));
      await tester.pumpAndSettle();
      await tester.ensureVisible(find.text('复制源码下载链接'));
      await tester.pumpAndSettle();
      expect(find.textContaining('AGPL-3.0-only'), findsOneWidget);
      expect(find.textContaining(SourceLink.url), findsOneWidget);
      await tester.pumpWidget(const SizedBox.shrink());
    });
  }

  testWidgets(
    'the name shows around the Dynamic Island only, on every page',
    (tester) async {
      tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
        const MethodChannel('xtrim/mesh'),
        (call) async => {'state': 'off', 'saved': true},
      );
      tester.view.devicePixelRatio = 1;
      addTearDown(tester.view.reset);
      for (final (size, top, shown) in [
        (const Size(402, 874), 62.0, true),
        (const Size(390, 844), 47.0, false),
        (const Size(874, 402), 62.0, false),
      ]) {
        tester.view.physicalSize = size;
        tester.view.padding = FakeViewPadding(top: top);
        tester.view.viewPadding = FakeViewPadding(top: top);
        await tester.pumpWidget(const XtrimApp());
        await tester.pumpAndSettle();
        expect(find.byType(Image), shown ? findsOneWidget : findsNothing);
        if (shown) {
          // Level with the middle of the island.
          expect(tester.getCenter(find.byType(Image)), const Offset(201, 32));
          await tester.tap(find.byTooltip('设置'));
          await tester.pumpAndSettle();
          expect(find.byType(BackButton), findsOneWidget);
          expect(tester.getCenter(find.byType(Image)), const Offset(201, 32));
        }
        await tester.pumpWidget(const SizedBox.shrink());
      }
    },
    variant: TargetPlatformVariant.only(TargetPlatform.iOS),
  );
  testWidgets('rates stay apart at every text size', (tester) async {
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    for (final width in [320.0, 402.0]) {
      for (final scale in [1.0, 1.4, 2.0, 3.1]) {
        tester.view.physicalSize = Size(width, 800);
        await tester.pumpWidget(
          MaterialApp(
            theme: appearance(Brightness.dark),
            home: MediaQuery(
              data: MediaQueryData(textScaler: TextScaler.linear(scale)),
              child: const Scaffold(
                body: Align(
                  alignment: Alignment.topLeft,
                  child: Padding(
                    padding: EdgeInsets.symmetric(horizontal: 24),
                    child: Rates(('接收', '发送'), down: 999.9, up: 888.8),
                  ),
                ),
              ),
            ),
          ),
        );
        final page = Offset.zero & Size(width, 800);
        Rect of(String rate) =>
            tester.getRect(find.text('$rate KB/s', findRichText: true));
        final down = of('999.9'), up = of('888.8');
        expect(down.overlaps(up), isFalse);
        expect(page.intersect(down), down);
        expect(page.intersect(up), up);
        expect(up.height, lessThan(down.height));
      }
    }
  });
  testWidgets('the stage rests while a rate keeps its step', (tester) async {
    await tester.pumpWidget(
      MaterialApp(
        theme: appearance(Brightness.dark),
        home: const Stage(child: SizedBox()),
      ),
    );
    final stage = tester.state<StageState>(find.byType(Stage));
    stage.aim(Shot.home, const Rect.fromLTWH(0, 0, 400, 380));
    Future<void> show(double rate) async =>
        stage.show(on: true, busy: false, down: rate, up: 1);
    await show(500);
    await tester.pumpAndSettle();
    await show(520);
    await tester.pump();
    await tester.pump(const Duration(milliseconds: 50));
    expect(tester.hasRunningAnimations, isFalse);
    await show(5000);
    await tester.pump();
    await tester.pump(const Duration(milliseconds: 50));
    expect(tester.hasRunningAnimations, isTrue);
    await tester.pumpAndSettle();
  });
  testWidgets('a screen reader hears what the switch is for', (tester) async {
    final handle = tester.ensureSemantics();
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('xtrim/mesh'),
      (call) async => {'state': 'off', 'saved': true},
    );
    await tester.pumpWidget(const XtrimApp());
    await tester.pumpAndSettle();
    expect(
      tester.getSemantics(find.byType(Switch)),
      isSemantics(label: '我的网络', hasToggledState: true, isToggled: false),
    );
    handle.dispose();
    await tester.pumpWidget(const SizedBox.shrink());
  });
  testWidgets('the plain look is chosen in settings and remembered', (
    tester,
  ) async {
    const host = MethodChannel('xtrim/look');
    var saved = false;
    final messenger = tester.binding.defaultBinaryMessenger;
    messenger.setMockMethodCallHandler(
      const MethodChannel('xtrim/mesh'),
      (call) async => {'state': 'off', 'saved': true},
    );
    messenger.setMockMethodCallHandler(host, (call) async {
      if (call.arguments case final bool plain) saved = plain;
      return saved;
    });
    addTearDown(() {
      messenger.setMockMethodCallHandler(host, null);
      plainLook.value = false;
    });
    await tester.pumpWidget(const XtrimApp());
    await tester.pumpAndSettle();
    // The stage is the only thing the plain look leaves out.
    final painted = find.descendant(
      of: find.byType(Stage),
      matching: find.byWidgetPredicate(
        (w) => w is CustomPaint && '${w.painter}'.contains('Stage'),
      ),
    );
    expect(painted, findsOneWidget);
    await tester.tap(find.byTooltip('设置'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('简洁外观'));
    await tester.pumpAndSettle();
    expect(saved, isTrue);
    expect(painted, findsNothing);
    plainLook.value = false;
    await loadLook();
    expect(plainLook.value, isTrue);
    await tester.pumpWidget(const SizedBox.shrink());
  });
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
    await tester.tap(find.text('开始使用'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('不是，加入网络'));
    await tester.pumpAndSettle();
    await tester.enterText(find.byType(TextField), '4158493600');
    await tester.tap(find.text('加入并连接'));
    await tester.pumpAndSettle();
    await tester.pump(const Duration(seconds: 1));
    expect(find.textContaining('未获 VPN 授权'), findsOneWidget);
    expect(find.textContaining('签名'), findsNothing);
    await tester.tap(find.text('开始使用'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('不是，加入网络'));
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
          ? find.byType(Plate)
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
    final offline = find.widgetWithText(Line, 'Offline');
    expect(tester.widget<Line>(offline).on, isFalse);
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
    expect(find.text('停用出口并重新连接'), findsOneWidget);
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

  testWidgets('a device shows the network behind it and whether it applies', (
    tester,
  ) async {
    tester.view.devicePixelRatio = 1;
    tester.view.physicalSize = const Size(320, 568);
    addTearDown(tester.view.reset);
    var active = true, local = false;
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('xtrim/mesh'),
      (call) async => {
        'state': 'up',
        'saved': true,
        'ip': '192.0.2.1',
        'peers': [
          {
            'name': 'Gateway',
            'ip': '192.0.2.2',
            'active': active,
            'subnet': '192.168.1.0/24',
            'subnetLocal': local,
          },
          {'name': 'Phone', 'ip': '192.0.2.3', 'active': true},
        ],
      },
    );
    await tester.pumpWidget(const XtrimApp());
    await tester.pumpAndSettle();
    await tester.tap(find.text('Phone'));
    await tester.pumpAndSettle();
    expect(find.textContaining('局域网'), findsNothing);
    await tester.tap(find.byType(BackButton));
    await tester.pumpAndSettle();
    Future<void> shows(String value, String text) async {
      await tester.tap(find.text('Gateway'));
      await tester.pumpAndSettle();
      final line = find.widgetWithText(Line, '局域网 192.168.1.0/24');
      expect(tester.widget<Line>(line).value, value);
      expect(tester.widget<Line>(line).text, contains(text));
      await tester.tap(find.byType(BackButton));
      await tester.pumpAndSettle();
    }

    await shows('可访问', '局域网 IP 访问');
    local = true;
    await tester.pump(const Duration(seconds: 1));
    await shows('走本地', '如果不在家');
    local = active = false;
    await tester.pump(const Duration(seconds: 1));
    await shows('待确认', '连接恢复后');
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
      expect(find.text('VPN 已启动'), findsWidgets);
      expect(find.text('0 / 0 在线'), findsNothing);
      expect(find.text('等待其他设备'), findsNothing);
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
      expect(find.text('已连接'), findsOneWidget);
      expect(find.text('1 / 1 在线'), findsOneWidget);
      reply = {'state': 'up', 'saved': true, 'reconnect': true};
      await tester.pump(const Duration(seconds: 1));
      await tester.pumpAndSettle();
      expect(find.textContaining('请断开再连接一次'), findsOneWidget);
      expect(find.text('已连接'), findsNothing);
      await tester.pumpWidget(const SizedBox.shrink());
    },
  );

  for (final mode in Brightness.values) {
    for (final (size, top) in const [
      (Size(320, 568), 20.0),
      (Size(375, 812), 44.0),
      (Size(390, 844), 47.0),
      (Size(414, 896), 48.0),
      (Size(393, 852), 59.0),
      (Size(430, 932), 59.0),
      (Size(402, 874), 62.0),
      (Size(440, 956), 62.0),
      (Size(420, 912), 68.0),
      (Size(852, 393), 0.0),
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

          expect(
            tester.getRect(find.byTooltip('设置')).top,
            greaterThanOrEqualTo(top),
          );
          expect(find.text('3 / 4 在线'), findsOneWidget);
          // The plate stays where it is, whatever the page shows.
          final plate = tester.getTopLeft(find.byType(Plate));
          void checkDisconnected() {
            final action = tester.getRect(find.byType(Plate));
            expect(action.height, greaterThanOrEqualTo(48));
            expect(action.right, size.width);
            expect(action.topLeft, plate);
            expect(
              tester.getRect(find.text('未连接', findRichText: true)).bottom,
              lessThan(action.top),
            );
          }

          expect(
            tester.getRect(find.text('出口节点')).bottom,
            lessThan(tester.getRect(find.text('网络设备')).top),
          );
          await tester.tap(find.byType(Switch));
          await tester.pump(const Duration(seconds: 1));
          await tester.pumpAndSettle();
          for (final label in ['—', '接收', '网络设备', '出口节点', '已断开']) {
            expect(find.text(label), findsNothing);
          }
          checkDisconnected();
          await tap('连接网络');
          await tap('家庭存储');
          expect(find.text('24 毫秒', findRichText: true), findsOneWidget);
          expect(tester.getTopLeft(find.byType(Plate)), plate);
          await tap('192.0.2.3');
          expect(clipboard, '192.0.2.3');
          expect(find.text('已复制地址'), findsOneWidget);
          await tester.pump(const Duration(seconds: 5));
          await tester.pumpAndSettle();
          await tester.tap(find.byType(BackButton));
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
          await tester.tap(find.byType(BackButton));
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
    await tester.tap(find.text('开始使用'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('不是，加入网络'));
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
    expect(find.text('等待其他设备'), findsOneWidget);
    expect(find.text('已连接'), findsNothing);
    await tester.pumpWidget(const SizedBox.shrink());
  });
}
