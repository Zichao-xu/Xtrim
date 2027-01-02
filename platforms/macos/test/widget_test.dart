// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:xtrim_ui/frame.dart';
import 'package:xtrim_ui/look.dart';
import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:xtrim/main.dart';
import 'package:xtrim/service.dart';

// Two schema 2 reports for the same exit, two seconds apart.
const exitMetrics = {
  'schema': 2, 'version': '68', 'since': 1798678480, 'observation': 'online', 'stateMs': 26000,
  'incidents': 3, 'recoveries': 1, 'interrupted': 1, 'gapped': 1, 'legacyRecoveries': 0, 'relapses': 1,
  'onlineMs': 270000, 'offlineMs': 24000, 'unknownMs': 8000, 'checkingMs': 4000,
  'localDownMs': 8000, 'unreachableMs': 6000, 'localDrops': 2, 'peerDrops': 1,
  'failures': 6, 'currentMs': 0, 'longestMs': 16000, 'recoveredMs': 4000, 'ageMs': 1000,
  'open': false, 'persisted': true, 'score': 90.00, 'downLoss': 8.00, 'searchLoss': 2.00,
  'assessedMs': 300000, 'monitoredMs': 320000, 'scoreCoverage': 93.75, 'coverage': 91.88,
  'availability': 91.84, 'leaseMs': 15000, 'minMs': 60000,
  'minuteMs': 60000, 'minuteOnlineMs': 40000, 'minuteOfflineMs': 12000, 'minuteSearchMs': 6000,
  'minuteLocalMs': 0, 'minuteOtherMs': 2000, 'minuteOutages': 1, 'minuteSearches': 1,
  'fiveMs': 300000, 'fiveOnlineMs': 250000, 'fiveOfflineMs': 24000, 'fiveSearchMs': 6000,
  'fiveLocalMs': 8000, 'fiveOtherMs': 12000, 'fiveOutages': 3, 'fiveSearches': 1,
  'timeline': '--------PPPPPP~~++++++++++++++----++++++++++++++++++++++++++',
  'recent': '1798678770,4000,3,1,1,1,4000|1798678724,16000,6,0,0,4,24000|1798678580,4000,4,0,0,1,-1',
};

final laterMetrics = {
  ...exitMetrics, 'stateMs': 28000, 'onlineMs': 272000, 'ageMs': 3000, 'score': 90.07,
  'downLoss': 7.95, 'searchLoss': 1.99, 'assessedMs': 302000, 'monitoredMs': 322000,
  'scoreCoverage': 93.79, 'coverage': 91.93, 'availability': 91.89,
  'minuteOnlineMs': 42000, 'minuteOfflineMs': 10000,
  'timeline': '------PPPPPP~~++++++++++++++----++++++++++++++++++++++++++++',
};

// An older saved recovery has a known offline duration but no measured interval.
final legacyMetrics = {
  ...laterMetrics, 'interrupted': 0, 'legacyRecoveries': 1,
  'recent': (laterMetrics['recent'] as String).replaceFirst(',4,0,0,1,-1', ',5,0,0,1,-1'),
};

// Observed the search but no internet verdict yet. A score of zero would be misleading.
final searchingMetrics = {
  ...exitMetrics, 'observation': 'searching', 'stateMs': 10000, 'ageMs': -1,
  'incidents': 0, 'recoveries': 0, 'interrupted': 0, 'gapped': 0, 'relapses': 0,
  'onlineMs': 0, 'offlineMs': 0, 'unknownMs': 2000, 'checkingMs': 0, 'localDownMs': 0,
  'unreachableMs': 10000, 'localDrops': 0, 'failures': 0, 'longestMs': 0, 'recoveredMs': 0,
  'score': null, 'downLoss': null, 'searchLoss': null, 'availability': null,
  'assessedMs': 10000, 'monitoredMs': 12000, 'scoreCoverage': 83.33, 'coverage': 0.0,
  for (final window in ['minute', 'five']) ...{
    '${window}Ms': 12000, '${window}OnlineMs': 0, '${window}OfflineMs': 0, '${window}SearchMs': 10000,
    '${window}LocalMs': 0, '${window}OtherMs': 2000, '${window}Outages': 0, '${window}Searches': 1,
  },
  'timeline': '??PPPPPPPPPP', 'recent': '',
};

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
    // MaterialApp resolves inherited translations from the locale list.
    tester.platformDispatcher.localesTestValue = [Locale(language)];
    addTearDown(tester.platformDispatcher.clearLocalesTestValue);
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

  Map<String, dynamic> report(Object? path, Object? internet, {String selected = 'b', String? connection}) {
    final json = state();
    final network = json['network'] as Map;
    network['exit'] = selected;
    final d = network['members'][0] as Map;
    if (path != null) d['path'] = path;
    if (connection != null) d['connection'] = connection;
    if (internet != null) d['internet'] = internet;
    return json;
  }

  test('path evidence overrides the engine, unknown values never prove an outage', () {
    for (final path in ['direct', 'relay', 'recovering', 'unknown', 'future', 42, null]) {
      final s = readStatus(Result(0, jsonEncode(report(path, 'offline', selected: '10.0.0.2'))))!;
      final d = s.gateway!;
      final verified = path == 'direct' || path == 'relay';
      expect(d.online, verified || path == null);
      expect(d.internet, verified ? 'offline' : 'unknown');
    }
    for (final internet in ['future', 'unknown', false, null]) {
      expect(Status(report('direct', internet)).gateway!.internet, 'unknown');
    }
    expect(Status(report('direct', 'offline', selected: '')).gateway, isNull);
  });

  test('connection overrides stale path and handshake, including malformed reports', () {
    for (final connection in ['no-uplink', 'searching', 'unknown', 'future', 42, null, 'connected']) {
      for (final path in ['direct', 'relay', 'recovering', 'unknown', null]) {
        final json = jsonDecode(jsonEncode(report(path, 'offline')));
        json['network']['members'][0]['connection'] = connection;
        json['tunnels'].last['peers'][0]['last_handshake_time_sec'] = DateTime.now().millisecondsSinceEpoch ~/ 1000;
        final d = readStatus(Result(0, jsonEncode(json)))!.gateway!;
        final connected = connection == 'connected';
        expect(d.online, connected, reason: 'connection=$connection path=$path');
        expect(d.internet, connected ? 'offline' : 'unknown');
        expect(d.milliseconds, connected && path == 'direct' ? 4.2 : null);
      }
    }
  });

  for (final language in ['zh', 'en']) {
    testWidgets('score follows the active exit across updates and panes ($language)', (tester) async {
      final badge = find.byKey(const ValueKey('exit-score-badge'));
      final details = find.byKey(const ValueKey('exit-score-details'));
      final json = report('direct', 'online', selected: '10.0.0.2', connection: 'connected');
      final network = json['network'] as Map;
      final peer = network['members'][0] as Map;
      final service = await show(tester, json, language: language);
      Future<void> update() async {
        service.status = readStatus(Result(0, jsonEncode(json)));
        service.notifyListeners();
        await tester.pumpAndSettle();
      }

      expect(badge, findsNothing); // Older service.
      service.names['b'] = 'Studio';
      peer['exitMetrics'] = {...exitMetrics, 'schema': 1};
      await update();
      expect(badge, findsNothing);
      peer['connection'] = 'searching';
      peer['exitMetrics'] = searchingMetrics;
      await update();
      expect(find.descendant(of: badge, matching: find.textContaining(t('寻找出口', 'Searching'))), findsOneWidget);
      expect(find.descendant(of: badge, matching: find.textContaining(t('数据不足', 'Insufficient data'))), findsOneWidget);
      expect(find.descendant(of: badge, matching: find.text('—')), findsOneWidget);
      peer['connection'] = 'connected';
      peer['exitMetrics'] = exitMetrics;
      await update();
      expect(badge, findsOneWidget);
      expect(find.descendant(of: badge, matching: find.text('90.00')), findsOneWidget);
      final initial = tester.getCenter(badge);
      await tester.drag(badge, const Offset(-100, 0));
      await tester.pumpAndSettle();
      expect(tester.getCenter(badge).dx, lessThan(initial.dx));
      await tester.tap(find.widgetWithText(Plate, t('出口节点', 'Exit')));
      await tester.pumpAndSettle();
      await tester.tap(badge);
      await tester.pumpAndSettle();
      expect(details, findsOneWidget);

      // The same device identified by its member id keeps its expanded score.
      network['exit'] = 'b';
      peer['exitMetrics'] = laterMetrics;
      await update();
      expect(details, findsOneWidget);
      expect(find.descendant(of: details, matching: find.text('90.07')), findsOneWidget);
      expect(find.descendant(of: details, matching: find.text('Studio')), findsOneWidget);
      expect(find.descendant(of: details, matching: find.text('42 s')), findsOneWidget);
      expect(find.descendant(of: details, matching: find.text('250 s')), findsOneWidget);
      final list = find.descendant(of: details, matching: find.byType(Scrollable));
      Future<void> reveal(Finder target) async {
        await tester.scrollUntilVisible(target, 200, scrollable: list);
        await tester.pumpAndSettle();
        expect(target, findsOneWidget);
      }
      await reveal(find.text('93.79%'));
      expect(find.text('91.93%'), findsOneWidget);
      await reveal(find.text('−7.95'));
      expect(find.text('−1.99'), findsOneWidget);
      final relayed = find.textContaining(RegExp(t('中继.*1 次', 'Relay.*1')));
      await reveal(relayed);
      expect(find.textContaining(RegExp(t('直连.*4 次', 'Direct.*4'))), findsOneWidget);
      expect(find.textContaining(RegExp(t('确认断网 16 s.*间隔 24 s', 'offline 16 s.*Elapsed 24 s'))), findsOneWidget);
      expect(find.textContaining(t('间隔 未知', 'Elapsed Unknown')), findsOneWidget);
      peer['exitMetrics'] = legacyMetrics;
      await update();
      await reveal(find.text(t('旧版已恢复', 'Earlier recovery')));
      expect(find.textContaining(t('已确认断网 4 s · 间隔 未知', 'Confirmed offline 4 s · Elapsed Unknown')), findsOneWidget);
      await tester.sendKeyEvent(LogicalKeyboardKey.escape);
      await tester.pumpAndSettle();
      expect(details, findsNothing);
      await tester.tap(badge);
      await tester.pumpAndSettle();
      expect(details, findsOneWidget);

      network['members'].add({
        'id': 'c', 'ip': '10.0.0.3', 'self': false, 'exit': true, 'connection': 'connected',
      });
      for (final selected in ['c', '']) {
        network['exit'] = selected;
        await update();
        expect(badge, findsNothing);
        expect(details, findsNothing);
      }
      network['exit'] = 'b';
      await update();
      expect(badge, findsOneWidget);
      peer['exit'] = false;
      await update();
      expect(badge, findsNothing);
      peer['exit'] = true;
      // While connecting, the indeterminate progress animation never settles.
      json['tunnels'].removeLast();
      service.status = readStatus(Result(0, jsonEncode(json)));
      service.notifyListeners();
      await tester.pump();
      expect(badge, findsNothing);
      json['running'] = false;
      await update();
      expect(badge, findsNothing);
      expect(tester.takeException(), isNull);
    });

    testWidgets('a searching member cannot become an exit through an old path ($language)', (tester) async {
      final json = report('direct', 'offline', selected: '', connection: 'searching');
      final service = await show(tester, json, language: language);
      expect(find.text(t('正在寻找设备', 'Searching for devices')), findsOneWidget);
      expect(find.text(t('正在寻找', 'Searching')), findsOneWidget);
      await tester.tap(find.text('10.0.0.2'), buttons: kSecondaryButton);
      await tester.pumpAndSettle();
      expect(find.text(t('复制地址', 'Copy address')), findsOneWidget);
      expect(find.text(t('设为出口节点', 'Use as exit')), findsNothing);
      await tester.tapAt(const Offset(5, 400));
      await tester.pumpAndSettle();
      final mixed = report('direct', 'offline', connection: 'connected');
      final members = mixed['network']['members'] as List;
      members.add({...members.first as Map<String, Object>, 'id': 'c', 'ip': '10.0.0.3', 'connection': 'no-uplink'});
      service.status = Status(mixed);
      service.notifyListeners();
      await tester.pumpAndSettle();
      expect(find.text(t('本机没网', 'No local network')), findsWidgets);
      expect(find.text(t('1 / 2 已接通', '1 / 2 connected')), findsOneWidget);
      expect(find.byType(Sheet), findsNothing);
      expect(service.status!.exitInternet, isNull);
    });

    testWidgets('member states follow the selected exit in the window and menu ($language)', (tester) async {
      tester.binding.handleAppLifecycleStateChanged(AppLifecycleState.resumed);
      late Map menu;
      tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(host, (call) async {
        if (call.method == 'menu') menu = call.arguments;
        return null;
      });
      final service = await show(tester, report('direct', 'online', connection: 'connected'), language: language);
      Future<void> update(String connection, String? path, String title, String label, {String internet = 'offline'}) async {
        service.status = Status(report(path, internet, connection: connection));
        service.notifyListeners();
        await tester.pumpAndSettle();
        expect(menu['title'], title);
        expect(menu['devices'].last['name'], contains(label));
        expect(menu['devices'].last['ip'], '10.0.0.2');
        expect(find.text(title), findsWidgets);
        expect(find.text(t('出口\n$label', 'Exit\n$label')), findsOneWidget);
        expect(find.byType(Sheet), findsNothing);
        expect(service.status!.exit, 'b');
        final n = connection == 'connected' ? 1 : 0;
        expect(find.text(t('$n / 1 已接通', '$n / 1 connected')), findsOneWidget);
      }

      final noNetwork = t('本机没网', 'No local network');
      final searching = t('正在寻找出口', 'Searching for exit');
      final connected = t('已接通', 'Connected');
      await update('no-uplink', 'direct', noNetwork, t('本机没网', 'No network'));
      expect(find.text(t('本机没网，已保留所选出口。', 'No local network. Your exit selection is saved.')), findsOneWidget);
      await tester.tap(find.widgetWithText(Plate, t('出口节点', 'Exit')));
      await tester.pumpAndSettle();
      await update('searching', 'relay', searching, t('正在寻找', 'Searching'));
      expect(find.text(t('已选择', 'Selected')), findsOneWidget);
      expect(tester.widget<Plate>(find.widgetWithText(Plate, t('不使用出口', 'No exit'))).onTap, isNotNull);
      await tester.tap(find.text('10.0.0.2').first);
      await tester.pumpAndSettle();
      expect(find.text(t('停用出口', 'Stop using this exit')), findsOneWidget);
      expect(find.text(t('往返延迟', 'Round trip')), findsNothing);
      await update('unknown', 'direct', t('连接待确认', 'Connection unconfirmed'), t('待确认', 'Unknown'));
      await update('connected', null, connected, connected, internet: 'checking');
      await update('connected', 'relay', connected, t('中继', 'Relayed'), internet: 'online');
      await update('connected', 'direct', connected, t('直连', 'Direct'), internet: 'online');
      service.status = Status(report('direct', 'offline', connection: 'connected'));
      service.notifyListeners();
      await tester.pumpAndSettle();
      expect(find.byType(Sheet), findsOneWidget);
      await update('no-uplink', 'direct', noNetwork, t('本机没网', 'No network'));
      await update('connected', 'relay', t('出口无法上网', 'Exit has no internet access'), t('中继', 'Relayed'));
      expect(tester.takeException(), isNull);
    });

    for (final plain in [false, true]) {
      testWidgets('manual exit warning and recovery ($language, plain=$plain)', (tester) async {
        plainLook.value = plain;
        addTearDown(() => plainLook.value = false);
        tester.binding.handleAppLifecycleStateChanged(AppLifecycleState.resumed);
        final service = await show(tester, report('direct', 'checking'), language: language);
        Future<void> update(Object? path, Object? internet, {String selected = 'b'}) async {
          service.status = Status(report(path, internet, selected: selected));
          service.notifyListeners();
          await tester.pumpAndSettle();
        }
        expect(find.text(t('正在确认出口能否上网。', 'Checking internet access through this exit.')), findsOneWidget);
        await update('recovering', 'offline');
        expect(find.text(t('正在恢复出口连接', 'Reconnecting to exit')), findsOneWidget);
        expect(find.byType(Sheet), findsNothing);
        await update('unknown', 'offline');
        expect(find.byType(Sheet), findsNothing);
        await update(null, 'offline');
        expect(find.byType(Sheet), findsNothing);
        await update('direct', 'offline', selected: '');
        expect(find.byType(Sheet), findsNothing);
        await update('direct', 'offline');
        expect(find.byType(Sheet), findsOneWidget);
        await tester.tap(find.text(t('查看出口', 'View exits')));
        await tester.pumpAndSettle();
        expect(find.widgetWithText(Plate, t('不使用出口', 'No exit')), findsOneWidget);
        expect(service.status!.exit, 'b');
        await update('relay', 'offline');
        expect(find.byType(Sheet), findsNothing);
        expect(find.text(t('出口\n中继', 'Exit\nRelayed')), findsOneWidget);
        await tester.tap(find.text('10.0.0.2').first);
        await tester.pumpAndSettle();
        expect(find.text(t('停用出口', 'Stop using this exit')), findsOneWidget);
        await update('direct', 'checking');
        await update('direct', 'offline');
        expect(find.byType(Sheet), findsNothing);
        await update('direct', 'online');
        expect(find.text(t('此出口可以上网。', 'This exit has internet access.')), findsOneWidget);
        await update('relay', 'offline');
        expect(find.byType(Sheet), findsOneWidget);
        await update('relay', 'online');
        expect(find.byType(Sheet), findsNothing);
        await update('direct', 'offline');
        expect(find.byType(Sheet), findsOneWidget);
        await update('direct', 'offline', selected: '');
        expect(find.byType(Sheet), findsNothing);
        expect(tester.takeException(), isNull);
      });
    }
    testWidgets('background fault is sent and cleared once ($language)', (tester) async {
      final events = <MethodCall>[];
      tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(host, (call) async {
        if (call.method != 'menu') events.add(call);
        return null;
      });
      tester.binding.handleAppLifecycleStateChanged(AppLifecycleState.inactive);
      addTearDown(() => tester.binding.handleAppLifecycleStateChanged(AppLifecycleState.resumed));
      final service = await show(tester, report('relay', 'offline'), language: language);
      service.notifyListeners();
      await tester.pumpAndSettle();
      expect(find.byType(Sheet), findsNothing);
      expect(events.single.method, 'exitAlert');
      expect(events.single.arguments['title'], t('出口无法上网', 'Exit has no internet access'));
      expect(events.single.arguments['body'], isNot(contains('10.0.0.2')));
      service.status = Status(report('direct', 'online'));
      service.notifyListeners();
      service.notifyListeners();
      await tester.pumpAndSettle();
      expect(events.map((e) => e.method), ['exitAlert', 'clearExitAlert']);
    });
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

  test('an invitation without a public address is complete', () {
    for (final size in [96, 122]) {
      expect(inviteCode.hasMatch('41584936${'ab' * (size - 4)}'), isTrue);
    }
    expect(inviteCode.hasMatch('41584936${'ab' * 90}'), isFalse);
    expect(inviteCode.hasMatch('ab' * 122), isFalse);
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

  test('a failed interface never shadows a healthy tunnel', () {
    final json = state();
    final tunnels = json['tunnels'] as List;
    final good = tunnels.last as Map<String, Object>;
    tunnels.insert(0, {...good, 'error': 'unreadable', 'peers': []});
    tunnels.insert(0, <String, Object>{'error': 'missing addresses'});
    expect(Status(json).devices.last.online, isTrue);
    tunnels.removeLast();
    expect(Status(json).connected, isFalse);
    expect(Status(json).devices.last.online, isFalse);
    expect(readStatus(Result(0, jsonEncode(json))), isNull);
    final malformed = state();
    (malformed['tunnels'] as List).last['peers'] = ['broken'];
    expect(readStatus(Result(0, jsonEncode(malformed))), isNull);
  });

  test('a missing socket is distinct from an interrupted reply', () async {
    final dir = Directory.systemTemp.createTempSync('xt');
    addTearDown(() => dir.deleteSync(recursive: true));
    final service = Service(socket: '${dir.path}/missing');
    await service.refresh();
    expect(service.installed, isFalse);
    expect(service.unavailable, isFalse);
  });

  test('polling lets a stalled state time out before the next request', () async {
    final dir = Directory.systemTemp.createTempSync('xt');
    final path = '${dir.path}/s';
    final server = await ServerSocket.bind(InternetAddress(path, type: InternetAddressType.unix), 0);
    final service = Service(socket: path);
    addTearDown(() async {
      service.dispose();
      await server.close();
      dir.deleteSync(recursive: true);
    });
    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(
      host, (call) async => call.method == 'programs' ? dir.path : null,
    );
    var requests = 0;
    server.listen((c) => c.listen((_) {
      if (++requests != 1) return; // Keep the second request open.
      c.write('${jsonEncode(state())}\nexit 0\n');
      c.close();
    }, onDone: c.destroy));
    await service.start();
    expect(service.status?.connected, isTrue);
    final changed = Completer<void>();
    service.addListener(() => changed.complete());
    await changed.future.timeout(const Duration(seconds: 10));
    expect(requests, 2);
    expect(service.unavailable, isTrue);
  });

  test('incomplete state clears stale readings without offering installation', () async {
    final dir = Directory.systemTemp.createTempSync('xt');
    final path = '${dir.path}/s';
    final server = await ServerSocket.bind(InternetAddress(path, type: InternetAddressType.unix), 0);
    addTearDown(() async {
      await server.close();
      dir.deleteSync(recursive: true);
    });
    final good = jsonEncode(state()..['api'] = 1);
    var reply = '$good\nexit 0\n';
    server.listen((c) => c.listen((bytes) {
      expect(utf8.decode(bytes), 'state\n\n');
      c.write(reply);
      c.close();
    }));
    final service = Service(socket: path);
    await service.refresh();
    expect(service.status?.connected, isTrue);
    for (reply in [
      '$good\n', '$good\nexit 1\n', '{broken\nexit 0\n', '{}\nexit 0\n',
      'bad prefix\n$good\nexit 0\n', '{"api":1,"version":"62","running":false,"tunnels":[]}\nexit 0\n',
      '${jsonEncode(state(running: false)..['session_active'] = 'false')}\nexit 0\n',
    ]) {
      await service.refresh();
      expect(service.loaded, isTrue);
      expect(service.installed, isTrue);
      expect(service.status, isNull);
      expect(service.rate, isNull);
    }
    expect((await service.act('up')).ok, isFalse);
    reply = '{"api":2}\nexit 0\n';
    await service.refresh();
    expect(service.unknown, isTrue);
    expect((await service.toggle()).ok, isFalse);
    reply = '$good\nexit 0\n';
    await service.refresh();
    expect(service.status?.connected, isTrue);
    expect(service.rate, isNull);
  });

  for (final language in ['zh', 'en']) {
    for (final (owner, json) in [
      ('a session before its tunnel appears', state(running: false)..['session_active'] = true),
      ('a matching tunnel on an older service', state()..['running'] = false),
    ]) {
      testWidgets('$owner blocks another controller ($language)', (tester) async {
        final service = await show(tester, json, language: language);
        expect(service.managedElsewhere, isTrue);
        expect(find.text(language == 'zh' ? '连接由其他程序管理' : 'Managed by another app'), findsOneWidget);
        expect(find.text(language == 'zh' ? '重试' : 'Retry'), findsOneWidget);
        expect(find.byType(Switch), findsNothing);
        expect(find.byType(InstallPage), findsNothing);
        expect((await service.toggle()).ok, isFalse);
        expect((await service.act('exit off')).ok, isFalse);
        final idle = state(running: false);
        if (json.containsKey('session_active')) idle['session_active'] = false;
        service.status = readStatus(Result(0, jsonEncode(idle)));
        service.notifyListeners();
        await tester.pumpAndSettle();
        expect(service.ready, isTrue);
        expect(find.byType(NetworkPage), findsOneWidget);
        expect(tester.takeException(), isNull);
      });
    }

    testWidgets('interrupted state offers a safe retry even inside settings ($language)', (tester) async {
      final service = await show(tester, state(), language: language);
      await tester.tap(find.byTooltip(language == 'zh' ? '设置' : 'Settings'));
      await tester.pumpAndSettle();
      service.status = null;
      service.notifyListeners();
      await tester.pumpAndSettle();
      expect(find.byType(InstallPage), findsNothing);
      expect(find.byType(SettingsPage), findsNothing);
      expect(find.byType(Switch), findsNothing);
      expect(find.text(language == 'zh' ? '重试' : 'Retry'), findsOneWidget);
      service.status = Status(state());
      service.notifyListeners();
      await tester.pumpAndSettle();
      expect(find.byType(NetworkPage), findsOneWidget);
      expect(tester.takeException(), isNull);
    });
  }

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
      expect(find.byType(SourceLink), findsOneWidget);
      await tester.tap(find.text(language == 'zh' ? '不是，加入网络' : 'No, join a network'));
      await tester.pumpAndSettle();
      await tester.enterText(find.byType(TextField), 'abc');
      await tester.pump();
      expect(tester.takeException(), null);
    });
  }

  testWidgets('authenticated names follow the device across search, exit and rename', (tester) async {
    final data = report('direct','online',connection:'connected');
    data['network']['members'][0]['name'] = 'BPI-R4';
    final service = await show(tester,data);
    final d = service.status!.gateway!;
    expect(find.text('BPI-R4'), findsWidgets);
    await tester.enterText(find.byType(TextField), 'bpi');
    await tester.pumpAndSettle();
    expect(find.text('10.0.0.2'), findsOneWidget);
    await tester.tap(find.text('出口节点'));
    await tester.pumpAndSettle();
    expect(find.text('BPI-R4'), findsWidgets);
    expect(find.text('未命名设备'), findsNothing);
    await service.rename(d,'工作室');
    await tester.pumpAndSettle();
    expect(find.text('工作室'),findsWidgets);
    await service.rename(d,'');
    await tester.pumpAndSettle();
    expect(find.text('BPI-R4'), findsWidgets);
    final lost = report('recovering','unknown',connection:'searching');
    service.status=Status(lost);
    expect(service.nameOf(service.status!.gateway!), 'BPI-R4');
    lost['network']['network']='another';
    service.status=Status(lost);
    expect(service.nameOf(service.status!.gateway!), isNull);
  });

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
    expect(find.text('移除“10.0.0.2”？'), findsOneWidget);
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
  for (final language in ['zh', 'en']) {
    testWidgets('appearance choices before joining ($language)', (tester) async {
      await show(tester, state(joined: false), language: language);
      await tester.tap(find.byTooltip(t('设置', 'Settings')));
      await tester.pumpAndSettle();
      expect(find.text(t('简洁外观','Plain look')), findsOneWidget);
      await tester.tap(find.text(t('背景','Background')));
      await tester.pumpAndSettle();
      for (final choice in [t('原版','Original'), t('折返','Foldback'), t('风与界面','Wind and Interface')]) {
        expect(find.text(choice), findsOneWidget);
      }
      await tester.tap(find.text(t('原版','Original')));
      await tester.pumpAndSettle();
      expect(find.text(t('背景','Background')), findsOneWidget);
    });

    testWidgets('settings offers the app source without using the service version ($language)', (tester) async {
      await show(tester, state(), language: language);
      await tester.tap(find.byTooltip(language == 'zh' ? '设置' : 'Settings'));
      await tester.pumpAndSettle();
      final link = find.text(language == 'zh' ? '复制源码下载链接' : 'Copy source download link');
      await tester.ensureVisible(link);
      await tester.pumpAndSettle();
      expect(find.textContaining('AGPL-3.0-only'), findsOneWidget);
      String? copied;
      tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(SystemChannels.platform, (call) async {
        if (call.method == 'Clipboard.setData') copied = call.arguments['text'];
        return null;
      });
      await tester.tap(link);
      await tester.pumpAndSettle();
      final path = SourceLink.release.isEmpty ? 'latest/download' : 'download/v${SourceLink.release}';
      expect(copied, 'https://github.com/Zichao-xu/Xtrim/releases/$path/Xtrim-Source.tar.gz');
    });
  }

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
