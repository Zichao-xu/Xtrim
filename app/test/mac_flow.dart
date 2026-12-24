// Run with flutter build macos --release -t test/mac_flow.dart, then launch
// the test bundle. Use the real macOS accessibility bridge and view throughout.
import 'dart:io';
import 'dart:ui' as ui;

import 'package:axis/look.dart';
import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:xtrim/main.dart';
import 'package:xtrim/service.dart';

import 'widget_test.dart' show state;

class _Demo extends Service {
  _Demo() : super(socket: '/nonexistent') {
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
  Future<void> refresh() async => notifyListeners();
}

Future<void> main() async {
  final binding = WidgetsFlutterBinding.ensureInitialized();
  final driver = LiveWidgetController(binding);
  final key = GlobalKey();
  final service = _Demo();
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
    await wait();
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
    await driver.tap(find.text(t('出口节点', 'Exits')).first);
    await wait();
    final mouse = await driver.createGesture(kind: PointerDeviceKind.mouse);
    await mouse.addPointer(location: driver.getCenter(peer));
    await mouse.moveTo(driver.getCenter(peer));
    await wait();
    await capture('07-exits');
    await driver.tap(find.byIcon(Icons.play_arrow_rounded).first);
    await wait(1000);
    if (service.status!.exit != 'b') throw StateError('enable');
    await capture('08-on');
    await driver.tap(find.text(t('不使用出口', 'No exit')));
    await wait(1000);
    if (service.status!.exit != '') throw StateError('disable');
    await capture('09-off');
    await mouse.removePointer();
    await driver.tap(find.text('10.0.0.3').first);
    await wait();
    await capture('10-offline');
    await driver.tap(find.byTooltip(t('设置', 'Settings')));
    await wait();
    await capture('settings');
    await driver.tap(find.byTooltip(t('关闭', 'Close')));
    await wait();
    service.status = Status(state(joined: false, running: false));
    await service.refresh();
    await wait();
    await capture('11-start');
    service.installed = false;
    await service.refresh();
    await wait();
    await capture('12-install');
    stdout.writeln('Mac flow passed');
    exit(0);
  } catch (e, st) {
    stderr.writeln('$e\n$st');
    exit(1);
  }
}
