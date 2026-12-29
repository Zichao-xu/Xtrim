// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

// Simulator-only smoke test. Launch the test bundle with -joined YES.
// No VPN action or change to network settings is required.
import 'dart:io';
import 'package:xtrim_ui/look.dart';
import 'package:axis/main.dart';
import 'package:xtrim_ui/stage.dart';
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';

Future<void> main() async {
  final driver = LiveWidgetController(
    WidgetsFlutterBinding.ensureInitialized(),
  );
  await loadLook();
  runApp(const XtrimApp());
  Future<void> wait([int ms = 650]) => driver.pump(Duration(milliseconds: ms));
  Future<void> tap(Finder target) async {
    await driver.tap(target.last);
    await wait();
  }

  Future<void> check(String label, Background expected, int count) async {
    final stage = driver.state<StageState>(find.byType(Stage));
    // A page with no reflective surface should not wake Flutter.
    final drawing = stage.drawing;
    final page = label.split('-').last;
    final scene = switch (page) {
      'settings' => Scene.settings,
      'guard' => Scene.guard,
      'network' => Scene.network,
      _ => Scene.dashboard,
    };
    if (drawing.scene != scene) throw StateError('Wrong page at $label');
    if (!drawing.light.visible) count = 0;
    for (var i = 0; i < 40 && drawing.light.value.length != count; i++) {
      await wait(200);
    }
    if (background.value != expected ||
        stage.drawing.light.value.length != count) {
      throw StateError('Renderer unavailable at $label');
    }
    stdout.writeln('CAPTURE $label');
    await wait(1800);
  }

  try {
    await wait(1300);
    stdout.writeln('INITIAL ${background.value.name}');
    await tap(find.byTooltip('设置'));
    for (final choice in [Background.register, Background.accord]) {
      await tap(find.text('背景'));
      await tap(find.text(choice.label));
      final n = choice == Background.register ? 23 : 4;
      await check('${choice.name}-settings', choice, n);
      await tap(find.text('自动守护'));
      await check('${choice.name}-guard', choice, n);
      await tap(find.byType(BackButton));
      await tap(find.text('网络信息'));
      await check('${choice.name}-network', choice, n);
      await tap(find.byType(BackButton));
      await tap(find.byType(BackButton));
      await check('${choice.name}-home', choice, n);
      await check('${choice.name}-later', choice, n);
      await tap(find.byTooltip('设置'));
    }
    stdout.writeln('MOTION PASSED');
  } catch (error, stack) {
    stderr.writeln('MOTION FAILED $error\n$stack');
  }
}
