// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'package:xtrim_ui/look.dart';
import 'package:axis/main.dart';
import 'package:axis/motion.dart';
import 'package:xtrim_ui/stage.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  testWidgets('only the current dashboard can send coarse rate steps', (
    tester,
  ) async {
    final messenger = tester.binding.defaultBinaryMessenger;
    final peer = {'name': 'Workspace', 'ip': '192.0.2.2', 'active': false};
    final report = <String, Object>{
      'state': 'up',
      'saved': true,
      'ip': '192.0.2.1',
      'peers': [peer],
      'time': 1.0,
      'rx': 0,
      'tx': 0,
    };
    messenger.setMockMethodCallHandler(const MethodChannel('xtrim/mesh'), (
      call,
    ) async {
      expect(call.method, 'status');
      return report;
    });
    await tester.pumpWidget(const XtrimApp());
    await tester.pumpAndSettle();
    final drawing = tester.state<StageState>(find.byType(Stage)).drawing;
    Map<String, Object> snapshot() => drawing.snapshot(
      const Size(402, 874),
      dark: false,
      still: false,
      paused: false,
    );
    Future<void> read(int rx, int tx) async {
      report['time'] = (report['time'] as double) + 1;
      report['rx'] = rx;
      report['tx'] = tx;
      await tester.pump(const Duration(seconds: 1));
      await tester.pump(const Duration(milliseconds: 100));
    }

    await read(100000, 0);
    expect(snapshot()['page'], 'waiting');
    expect(snapshot()['down'], 0);
    peer['active'] = true;
    await read(200000, 1000);
    expect(snapshot()['page'], 'up');
    expect(snapshot()['down'], level(100));
    await read(202000, 1001000);
    expect(snapshot()['page'], 'send');
    expect(snapshot()['up'], level(1000));
    expect(snapshot().toString(), isNot(contains('Workspace')));
    expect(snapshot().toString(), isNot(contains('192.0.2.')));
    drawing.scene = Scene.guard;
    expect(snapshot()['up'], 0);
    expect(snapshot()['page'], 'guard');
    await tester.pumpWidget(const SizedBox.shrink());
  });

  testWidgets(
    'select both live drawings, then restore the unmodified stage',
    (tester) async {
      tester.view.devicePixelRatio = 1;
      tester.view.physicalSize = const Size(402, 874);
      addTearDown(tester.view.reset);
      final messenger = tester.binding.defaultBinaryMessenger;
      const host = MethodChannel('xtrim/look');
      String name = 'original';
      bool plain = false;
      final sent = <Map>[];
      late MethodChannel view;
      final views = <String>[];
      messenger.setMockMethodCallHandler(host, (call) async {
        if (call.method == 'plain') {
          if (call.arguments is bool) plain = call.arguments;
          return plain;
        }
        if (call.arguments is String) name = call.arguments;
        return name;
      });
      messenger.setMockMethodCallHandler(const MethodChannel('xtrim/mesh'), (
        call,
      ) async {
        expect(call.method, 'status');
        return {
          'state': 'off',
          'saved': true,
          'trusted': ['Studio'],
          'guard': true,
        };
      });
      messenger.setMockMethodCallHandler(SystemChannels.platform_views, (
        call,
      ) async {
        if (call.method == 'create') {
          final args = call.arguments as Map;
          expect(args['viewType'], 'xtrim/background');
          final params = args['params'] as Uint8List;
          views.add(
            const StandardMessageCodec().decodeMessage(
                  ByteData.sublistView(params),
                )
                as String,
          );
          view = MethodChannel('xtrim/background/${args['id']}');
          messenger.setMockMethodCallHandler(view, (method) async {
            expect(method.method, 'update', reason: 'Do not poll for light');
            sent.add(method.arguments as Map);
            return null;
          });
          return 1;
        }
        return null;
      });
      addTearDown(() {
        plainLook.value = false;
        background.value = Background.original;
      });
      Future<void> tap(Finder f) async {
        await tester.tap(f.last);
        await tester.pumpAndSettle();
      }

      await loadLook();
      await tester.pumpWidget(const XtrimApp());
      await tester.pumpAndSettle();
      expect(find.text('守护待命'), findsOneWidget);
      final bounds = tester.getRect(find.text('守护设置'));
      expect(views, isEmpty);
      for (final choice in [
        Background.register,
        Background.accord,
        Background.original,
      ]) {
        await tap(find.byTooltip('设置'));
        await tap(find.text('背景'));
        await tap(find.text(choice.label));
        expect(name, choice.name);
        await tap(find.byType(BackButton));
        expect(tester.getRect(find.text('守护设置')), bounds);
        if (choice == Background.original) break;
        expect(sent.last['page'], 'home');
        expect(sent.last['light'], isTrue);
        final light = tester
            .state<StageState>(find.byType(Stage))
            .drawing
            .light;
        final n = choice == Background.accord ? 4 : 23;
        Future<void> deliver(List<num> values) async {
          await messenger.handlePlatformMessage(
            view.name,
            view.codec.encodeMethodCall(MethodCall('light', values)),
            (_) {},
          );
          await tester.pump();
        }

        await deliver(List<double>.filled(n, .24));
        expect(light.value, hasLength(n));
        await deliver([double.nan]);
        expect(light.value.first, .24);
        await tester.pump(const Duration(milliseconds: 250));
        expect(sent.last['bottom'], greaterThan(bounds.bottom));
        expect(sent.last['top'], lessThan(bounds.top));
        expect(sent.last.toString(), isNot(contains('Studio')));
        await tap(find.text('守护设置'));
        expect(sent.last['page'], 'guard');
        await tap(find.byType(BackButton));
        expect(sent.last['page'], 'home');
        // A new instance reads the persisted choice before showing the first frame.
        await tester.pumpWidget(const SizedBox.shrink());
        background.value = Background.original;
        await loadLook();
        expect(background.value, choice);
        await tester.pumpWidget(const XtrimApp());
        await tester.pumpAndSettle();
      }
      expect(find.byType(Motion), findsNothing);
      expect(views, ['register', 'register', 'accord', 'accord']);
      await tester.pumpWidget(const SizedBox.shrink());
    },
    variant: const TargetPlatformVariant({
      TargetPlatform.iOS,
      TargetPlatform.android,
    }),
  );
}
