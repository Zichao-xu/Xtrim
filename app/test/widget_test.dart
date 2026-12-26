import 'dart:convert';
import 'dart:io';

import 'package:axis/frame.dart';
import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:xtrim/main.dart';
import 'package:xtrim/service.dart';

Map<String, dynamic> state({bool running = true, bool joined = true, bool admin = true}) => {
  'version': '1',
  'running': running,
  'network': !joined
      ? null
      : {
          'network': 'ab',
          'admin': admin,
          'exit': '',
          'members': [
            {'id': 'b', 'ip': '10.0.0.2', 'name': 'member-b', 'self': false, 'exit': true, 'subnet': '-'},
            {'id': 'a', 'ip': '10.0.0.1', 'name': 'member-1', 'self': true, 'exit': false, 'subnet': '-'},
          ],
        },
  'tunnels': [
    // another program's tunnel on the same engine comes first
    {
      'interface': 'axis1',
      'addresses': ['10.9.0.1/32'],
      'peers': <Object>[],
    },
    if (running)
      {
        'interface': 'axis0',
        'addresses': ['10.0.0.1/32'],
        'peers': [
          {
            'allowed_ips': ['10.0.0.2/32'],
            'last_handshake_time_sec': 0,
            'rx_bytes': 1500,
            'tx_bytes': 20,
            'paths': [
              {'state': 'up', 'rtt_usec': 4200},
            ],
          },
        ],
      },
  ],
};

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  const host = MethodChannel('xtrim/host');
  setUp(() => TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(host, (_) async => null));

  Future<Service> show(WidgetTester tester, Map<String, dynamic>? json, {String language = 'zh'}) async {
    tester.platformDispatcher.localeTestValue = Locale(language);
    addTearDown(tester.platformDispatcher.clearLocaleTestValue);
    tester.view.physicalSize = const Size(780, 500);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    final service = Service(socket: '/nonexistent')
      ..loaded = true
      ..installed = json != null
      ..status = json == null ? null : Status(json);
    await tester.pumpWidget(XtrimApp(service: service));
    await tester.pumpAndSettle();
    return service;
  }

  testWidgets('a device shows the network behind it', (tester) async {
    final json = state();
    final member = (json['network'] as Map)['members'][0] as Map<String, dynamic>;
    member['subnet'] = '192.168.1.0/24';
    member['subnetLocal'] = false;
    for (final (local, value) in [(false, 'Reachable'), (true, 'Local')]) {
      member['subnetLocal'] = local;
      await show(tester, json, language: 'en');
      await tester.tap(find.text('10.0.0.2').first);
      await tester.pumpAndSettle();
      expect(find.widgetWithText(Line, 'Local network 192.168.1.0/24'), findsOneWidget);
      expect(find.text(value), findsOneWidget);
      await tester.pumpWidget(const SizedBox.shrink());
    }
  });

  test('status joins members with this network\'s tunnel', () {
    final s = Status(state());
    expect(s.devices.map((d) => d.ip), ['10.0.0.1', '10.0.0.2']);
    expect(s.connected, true);
    expect(s.devices.last.online, true);
    expect(s.devices.last.milliseconds, 4.2);
    expect(Status(state(running: false)).devices.last.online, false);
  });

  test('the socket reply is split into output and exit code', () async {
    final path = '${Directory.systemTemp.createTempSync('xt').path}/s';
    final server = await ServerSocket.bind(InternetAddress(path, type: InternetAddressType.unix), 0);
    server.listen(
      (c) => c.cast<List<int>>().transform(utf8.decoder).listen((request) {
        c.write('got ${request.split('\n').take(2).join('|')}\nXtrim: incorrect passphrase\nexit 3\n');
        c.close();
      }),
    );
    final result = await Service(socket: path).run('invite', 'pw');
    expect(result.code, 3);
    expect(result.wrongPassphrase, true);
    expect(result.text, startsWith('got invite|pw\n'));
    await server.close();
  });

  test('the state is read in any field order, below messages and with unknown fields', () async {
    final path = '${Directory.systemTemp.createTempSync('xt').path}/s';
    final server = await ServerSocket.bind(InternetAddress(path, type: InternetAddressType.unix), 0);
    server.listen(
      (c) => c.listen((_) {
        c.write('Xtrim: cannot read {membership}\n{oops\n{"tunnels":[]\n,"network":null,"later":1,"running":false,"version":"62"}\nexit 0\n');
        c.close();
      }),
    );
    final service = Service(socket: path);
    await service.refresh();
    expect(service.installed, true);
    expect(service.status!.joined, false);
    expect(service.unknown, false);
    await server.close();
  });

  test('only newer programs are offered', () {
    expect([for (final (a, b) in [('62', '61'), ('62', '62'), ('61', '62'), ('dev', '62'), ('62', null)]) isNewer(a, b)],
        [true, false, false, false, false]);
  });

  for (final language in ['zh', 'en']) {
    testWidgets('newer programs than this app knows leave the network alone ($language)', (tester) async {
      await show(tester, state()..['api'] = 2, language: language);
      expect(find.byType(OldAppPage), findsOneWidget);
      expect(find.byType(InstallPage), findsNothing);
      expect(tester.takeException(), null);
    });
  }

  for (final language in ['zh', 'en']) {
    testWidgets('every page fits the smallest window ($language)', (tester) async {
      await show(tester, null, language: language);
      expect(find.byType(InstallPage), findsOneWidget);
      await show(tester, state(joined: false), language: language);
      await tester.pump();
      expect(find.byType(StartPage), findsOneWidget);
      await tester.tap(find.byType(Line));
      await tester.pumpAndSettle();
      await tester.enterText(find.byType(TextField), 'abc');
      await tester.pump();
      expect(tester.takeException(), null);
    });
  }

  testWidgets('devices can be read, found and removed', (tester) async {
    await show(tester, state());
    expect(find.text('1 / 1 在线'), findsOneWidget);
    await tester.tap(find.text('10.0.0.2'));
    await tester.pumpAndSettle();
    expect(find.text('4 毫秒', findRichText: true), findsOneWidget);
    expect(find.text('设为出口节点'), findsOneWidget);
    expect(find.textContaining('member-'), findsNothing);
    await tester.enterText(find.byType(TextField), 'nothing');
    await tester.pumpAndSettle();
    expect(find.text('没有找到'), findsOneWidget);
    await tester.ensureVisible(find.text('移除设备'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('移除设备'));
    await tester.pumpAndSettle();
    expect(find.text('移除“未命名设备”？'), findsOneWidget);
  });

  testWidgets('the menu of a device, and its filter on every page', (tester) async {
    await show(tester, state());
    await tester.tap(find.text('10.0.0.2'), buttons: kSecondaryButton);
    await tester.pumpAndSettle();
    expect(find.text('复制地址'), findsOneWidget);
    await tester.tapAt(const Offset(5, 400));
    await tester.pumpAndSettle();
    await tester.enterText(find.byType(TextField), 'nothing');
    await tester.pumpAndSettle();
    await tester.tap(find.text('出口节点'));
    await tester.pumpAndSettle();
    expect(find.text('nothing'), findsOneWidget);
    expect(find.text('没有找到'), findsOneWidget);
    expect(find.text('10.0.0.2'), findsOneWidget);
    await tester.tap(find.byType(BackButton));
    await tester.pumpAndSettle();
    expect(find.byType(Rates), findsOneWidget);
  });

  testWidgets('the exit page follows the active exit and can always be left', (tester) async {
    final json = state();
    final network = json['network'] as Map;
    final members = network['members'] as List;
    members.add({...members.first as Map<String, Object>, 'id': 'c', 'ip': '10.0.0.3'});
    network['exit'] = 'c';
    final service = await show(tester, json, language: 'en');
    await tester.tap(find.widgetWithText(Plate, 'Exit'));
    await tester.pumpAndSettle();
    expect(find.text('In use'), findsOneWidget);
    Plate off() => tester.widget(find.widgetWithText(Plate, 'No exit'));
    expect((off().quiet, off().onTap == null), (false, false));
    for (final member in members) {
      member['exit'] = false;
    }
    service.status = Status(json);
    service.notifyListeners();
    await tester.pumpAndSettle();
    expect(off().onTap, isNotNull);
    expect(find.text('Unavailable'), findsOneWidget);
    expect(find.text('No device in this network can be an exit yet'), findsOneWidget);
    network['exit'] = '';
    service.status = Status(json);
    service.notifyListeners();
    await tester.pumpAndSettle();
    expect((off().quiet, off().onTap == null), (true, true));
  });

  testWidgets('a screen reader hears what the switch is for', (tester) async {
    final handle = tester.ensureSemantics();
    await show(tester, state());
    expect(tester.getSemantics(find.byType(Switch).first), isSemantics(label: '连接网络', hasToggledState: true));
    handle.dispose();
  });
  testWidgets('settings shows this Mac and opens its name editor', (tester) async {
    await show(tester, state());
    await tester.tap(find.byTooltip('设置'));
    await tester.pumpAndSettle();
    expect(find.text('后台版本'), findsOneWidget);
    await tester.tap(find.text('本机名称').first);
    await tester.pumpAndSettle();
    expect(find.byType(NameForm), findsOneWidget);
  });

  testWidgets('without a connection there is one button', (tester) async {
    await show(tester, state(running: false));
    expect(find.text('连接网络'), findsOneWidget);
    expect(find.text('网络设备'), findsNothing);
  });

  testWidgets('only the first device offers to add or remove', (tester) async {
    await show(tester, state(admin: false));
    await tester.tap(find.text('10.0.0.2'));
    await tester.pumpAndSettle();
    expect(find.text('添加设备'), findsNothing);
    expect(find.text('移除设备'), findsNothing);
  });
}
