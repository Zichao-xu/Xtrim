// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

// Run with flutter build macos --release -t test/mac_flow.dart, then launch
// the test bundle. Use the real macOS accessibility bridge and view throughout.
import 'dart:io';
import 'dart:ui' as ui;

import 'package:xtrim_ui/look.dart';
import 'package:flutter/gestures.dart' show kSecondaryButton;
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:xtrim/main.dart';
import 'package:xtrim/service.dart';

import 'widget_test.dart' show exitMetrics, laterMetrics, legacyMetrics, searchingMetrics, state;

class _Demo extends Service {
  _Demo(String socket) : super(socket: socket) {
    loaded = true;
    status = Status(state(running: false));
    names = {'b': 'Studio', 'c': 'Home', 'd': 'Workshop MacBook Pro', 'e': 'Mini'};
  }

  @override
  Future<Result> run(String verb, [String secret = '']) async {
    await Future<void>.delayed(const Duration(milliseconds: 600));
    status = Status(state(running: verb != 'down'));
    rate = (down: 126.4, up: 8.7);
    final members = status!.json['network']['members'] as List;
    for (final (index, id) in ['c', 'd', 'e'].indexed) {
      members.add({...members.first as Map<String, Object>, 'id': id, 'ip': '10.0.0.${index + 3}', 'exit': id == 'c'});
    }
    status!.json['network']['exit'] = verb == 'exit 10.0.0.2' ? 'b' : '';
    return Result(0, '');
  }

  @override
  Future<String?> secret() async => 'demo';

  @override
  Future<void> refresh() async => notifyListeners();
}

Future<void> main() async {
  final binding = WidgetsFlutterBinding.ensureInitialized();
  final driver = LiveWidgetController(binding);
  final key = GlobalKey();
  // Answers an invitation and keeps it open, like the real program.
  final folder = Directory.systemTemp.createTempSync('xt');
  final server = await ServerSocket.bind(InternetAddress('${folder.path}/s', type: InternetAddressType.unix), 0);
  server.listen((c) => c.write('${'4a' * 150}\n'));
  final service = _Demo('${folder.path}/s');
  await loadLook(); // -plainLook YES on the command line shows the plain look
  runApp(
    RepaintBoundary(
      key: key,
      child: XtrimApp(service: service),
    ),
  );
  Future<void> wait([int ms = 350]) => driver.pump(Duration(milliseconds: ms));
  Future<void> capture(String name) async {
    await wait(200);
    stdout.writeln("$name semantics=${binding.platformDispatcher.semanticsEnabled}");
    final folder = Platform.environment['XTRIM_SHOTS'];
    if (folder == null) return;
    final boundary = key.currentContext!.findRenderObject()! as RenderRepaintBoundary;
    final image = await boundary.toImage();
    final data = await image.toByteData(format: ui.ImageByteFormat.png);
    await File('$folder/$name.png').writeAsBytes(data!.buffer.asUint8List());
    image.dispose();
  }

  try {
    await wait(950);
    await capture('01-off');
    await driver.tap(find.text(t('连接网络', 'Connect')));
    await capture('02-starting');
    await wait(900);
    await capture('03-self');
    final peer = find.text('10.0.0.2').first;
    await driver.tap(peer);
    await wait(900);
    await capture('04-peer');
    for (var i = 0; i < 5; i++) {
      await driver.tap(peer, buttons: kSecondaryButton);
      await wait();
      if (find.text(t('复制地址', 'Copy address')).evaluate().isEmpty) throw StateError('menu');
      if (i == 0) await capture('05-menu');
      await service.refresh();
      await driver.tapAt(const Offset(5, 400));
      await wait();
    }
    await driver.tap(find.byType(TextField));
    await wait();
    final edit = driver.state<EditableTextState>(find.byType(EditableText));
    edit.updateEditingValue(const TextEditingValue(text: 'Studio'));
    await wait();
    await capture('06-search');
    edit.updateEditingValue(TextEditingValue.empty);
    await wait();
    await driver.tap(find.text('10.0.0.1').first);
    await wait();
    await driver.tap(find.text(t('出口节点', 'Exit')).first);
    await wait(900);
    await capture('07-exits');
    await driver.tap(find.text('10.0.0.2').last);
    await wait(1600);
    if (service.status!.exit != 'b') throw StateError('enable');
    await capture('08-on');
    Future<void> report(String? path, String internet, String name, {String? connection}) async {
      final json = service.status!.json;
      final device = json['network']['members'][0] as Map;
      if (path == null) {
        device.remove('path');
      } else {
        device['path'] = path;
      }
      if (connection != null) {
        device['connection'] = connection;
        for (final peer in (json['network']['members'] as List).skip(1)) {
          if (peer['self'] != true) peer['connection'] = connection == 'no-uplink' ? 'no-uplink' : 'searching';
        }
      }
      device['internet'] = internet;
      service.status = Status(json);
      await service.refresh();
      await wait();
      await capture(name);
    }
    await report('recovering', 'unknown', '08a-recovering');
    await report('relay', 'checking', '08b-relayed');
    // Only exercise the foreground sheet, never ask for notification permission in this demo.
    if (binding.lifecycleState == AppLifecycleState.resumed) {
      await report('relay', 'offline', '08c-no-internet');
      if (find.byType(Sheet).evaluate().length != 1) throw StateError('missing exit warning');
    }
    await report('direct', 'online', '08d-recovered');
    if (find.byType(Sheet).evaluate().isNotEmpty) throw StateError('stale exit warning');
    await report('recovering', 'unknown', '08e-no-uplink', connection: 'no-uplink');
    await report('recovering', 'unknown', '08f-searching', connection: 'searching');
    await report(null, 'checking', '08g-connected', connection: 'connected');
    if (service.status!.exit != 'b' || find.byType(Sheet).evaluate().isNotEmpty) throw StateError('lost exit selection');
    final badge = find.byKey(const ValueKey('exit-score-badge'));
    final details = find.byKey(const ValueKey('exit-score-details'));
    if (badge.evaluate().isNotEmpty) throw StateError('score shown without a report');
    final device = service.status!.json['network']['members'][0] as Map;
    device['exitMetrics'] = searchingMetrics;
    await report('recovering', 'unknown', '08g-search', connection: 'searching');
    await driver.tap(badge);
    await capture('08g-search-details');
    await driver.tap(find.descendant(of: details, matching: find.byIcon(Icons.close)));
    await wait();
    device['exitMetrics'] = exitMetrics;
    await report('direct', 'online', '08h-score', connection: 'connected');
    await driver.tap(badge);
    await capture('08i-details');
    if (details.evaluate().length != 1) throw StateError('missing score details');
    device['exitMetrics'] = laterMetrics;
    await report('direct', 'online', '08j-updated', connection: 'connected');
    if (details.evaluate().length != 1 || find.text('90.07').evaluate().isEmpty) throw StateError('score did not update');
    final list = find.descendant(of: details, matching: find.byType(ListView));
    for (final section in ['costs', 'totals', 'history', 'events']) {
      await driver.drag(list, Offset(0, -driver.getSize(list).height * .8));
      await wait();
      await capture('08j-$section');
    }
    device['exitMetrics'] = legacyMetrics;
    await report('direct', 'online', '08j-legacy', connection: 'connected');
    await driver.drag(list, Offset(0, -driver.getSize(list).height));
    await wait();
    await capture('08j-legacy-event');
    if (find.text(t('旧版已恢复', 'Earlier recovery')).evaluate().isEmpty) throw StateError('missing earlier recovery');
    device.remove('exitMetrics');
    await report('direct', 'online', '08k-no-report', connection: 'connected');
    if (details.evaluate().isNotEmpty || badge.evaluate().isNotEmpty) throw StateError('stale score');
    await driver.tap(find.text(t('不使用出口', 'No exit')));
    await wait(1600);
    if (service.status!.exit != '') throw StateError('disable');
    await capture('09-off');
    await driver.tap(find.text('10.0.0.3').first);
    await wait(900);
    await capture('10-offline');
    await driver.tap(find.text(t('添加设备', 'Add device')));
    await wait(1200);
    await capture('10b-invite');
    if (find.text(t('复制邀请码', 'Copy invitation')).evaluate().isEmpty) throw StateError('invite');
    await driver.tap(find.byType(BackButton));
    await wait(900);
    await driver.tap(find.byTooltip(t('设置', 'Settings')));
    await wait(900);
    await capture('settings');
    await driver.tap(find.byType(BackButton));
    await wait(900);
    service.status = Status(state(joined: false, running: false));
    await service.refresh();
    await wait(900);
    await capture('11-start');
    await driver.tap(find.text(t('不是，加入网络', 'No, join a network')));
    await wait(900);
    await capture('11b-join');
    await driver.tap(find.byType(BackButton));
    await wait(900);
    service.installed = false;
    await service.refresh();
    await wait();
    await capture('12-install');
    folder.deleteSync(recursive: true);
    stdout.writeln('Mac flow passed');
    exit(0);
  } catch (e, st) {
    stderr.writeln('$e\n$st');
    exit(1);
  }
}
