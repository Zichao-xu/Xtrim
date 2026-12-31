// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Run in a separate local test bundle. No Xtrim service or network is opened.
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:xtrim/main.dart';
import 'package:xtrim/service.dart';
import 'package:xtrim_ui/look.dart';
import 'package:xtrim_ui/stage.dart';

import 'widget_test.dart' show state;

Future<void> main() async {
  final driver = LiveWidgetController(
    WidgetsFlutterBinding.ensureInitialized(),
  );
  final service = Service()
    ..loaded = true
    ..status = Status(state());
  await loadLook();
  runApp(XtrimApp(service: service));
  Future<void> wait() => driver.pump(const Duration(milliseconds: 600));
  Future<void> tap(Finder finder) async {
    await driver.tap(finder.last);
    await wait();
  }

  try {
    await wait();
    await tap(find.byTooltip(t('设置', 'Settings')));
    for (final style in [
      Background.register,
      Background.accord,
      Background.original,
    ]) {
      await tap(find.text(t('背景', 'Background')));
      await tap(find.text(style.label));
      await loadLook();
      if (activeBackground != style) throw StateError('Choice lost');
      await tap(find.byType(BackButton));
      final drawing = driver.state<StageState>(find.byType(Stage)).drawing;
      if (style != Background.original) {
        for (var n = 0; n < 10 && drawing.light.value.isEmpty; n++) {
          await wait();
        }
        if (drawing.light.value.length !=
            (style == Background.register ? 23 : 4)) {
          throw StateError('No renderer samples for $style');
        }
      }
      stdout.writeln('PASS $style');
      await tap(find.byTooltip(t('设置', 'Settings')));
    }
    exit(0);
  } catch (error, stack) {
    stderr.writeln('$error\n$stack');
    exit(1);
  }
}
