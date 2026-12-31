// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:xtrim_ui/connection.dart';
import 'package:xtrim_ui/exit_score.dart';

/// One device of the network, joined from its membership and its tunnel state.
class Device {
  Device(this.member, this.peer);
  final Map<String, dynamic> member;
  final Map<String, dynamic>? peer;

  String get id => member['id'] as String;
  String get ip => member['ip'] as String;
  bool get self => member['self'] as bool;
  String? get reportedName {
    final value = member['name'];
    if (value is! String) return null;
    final label = value.trim();
    // Generated roster slots are identifiers, not device names.
    if (label.isEmpty || label == 'member-1' || label == 'member-${id.substring(0, min(12, id.length))}') return null;
    return label;
  }
  bool get canExit => member['exit'] as bool;

  /// The network behind it, and whether this Mac is on that range itself.
  String? get subnet => member['subnet'] == '-' ? null : member['subnet'] as String?;
  bool get subnetLocal => member['subnetLocal'] == true;

  MemberConnection? get connection => MemberConnection.read(member);

  String? get path => !member.containsKey('path') ? null : switch (member['path']) {
    'direct' => 'direct',
    'relay' => 'relay',
    'recovering' => 'recovering',
    _ => 'unknown',
  };

  bool get hasReport => connection != null || path != null;
  bool get reachable => connection == null
      ? path == 'direct' || path == 'relay'
      : connection == MemberConnection.connected;
  String get internet => !reachable ? 'unknown' : switch (member['internet']) {
    'online' => 'online',
    'offline' => 'offline',
    'checking' => 'checking',
    _ => 'unknown',
  };

  Map<String, dynamic>? get _path => (peer?['paths'] as List? ?? [])
      .cast<Map<String, dynamic>>()
      .where((p) => p['state'] == 'up')
      .firstOrNull;

  /// Only old services without a member report need the engine fallback.
  /// Even a recent handshake can belong to the local bridge.
  bool get online {
    if (hasReport) return reachable;
    final last = peer?['last_handshake_time_sec'] as int? ?? 0;
    final now = DateTime.now().millisecondsSinceEpoch ~/ 1000;
    return _path != null || (last > 0 && now - last < 180);
  }

  double? get milliseconds {
    if (hasReport && (!reachable || path != 'direct')) return null;
    final us = _path?['rtt_usec'] as int? ?? 0;
    return us == 0 ? null : us / 1000;
  }

  int get received => peer?['rx_bytes'] as int? ?? 0;
  int get sent => peer?['tx_bytes'] as int? ?? 0;
}

/// The reply to "state".
class Status {
  Status(this.json);
  final Map<String, dynamic> json;

  Map<String, dynamic>? get _network => json['network'] as Map<String, dynamic>?;
  String get version => json['version'] as String;

  /// The contract the programs speak; the ones before it had no number and speak the first.
  int get api => json['api'] as int? ?? 1;
  bool get running => json['running'] as bool;
  bool get joined => _network != null;
  String get network => _network?['network'] as String? ?? '';
  bool get admin => _network?['admin'] as bool? ?? false;
  String get exit => _network?['exit'] as String? ?? '';

  late final List<Device> devices = _devices();
  Device? get self => devices.where((d) => d.self).firstOrNull;
  late final Device? gateway = devices.where((d) =>
      !d.self && d.canExit && exit.isNotEmpty && (exit == d.id || exit == d.ip)).firstOrNull;
  // A local network loss is reported on members but applies to the whole Mac.
  late final bool noUplink = devices.any((d) => !d.self && d.connection == MemberConnection.noUplink);
  String? get exitInternet => noUplink ? null : gateway?.internet;

  ExitScore? exitScore(String name) {
    final d = gateway;
    if (d == null || !connected) return null;
    final internet = d.member['internet'];
    return ExitScore.read(
      d.member['exitMetrics'],
      name: name,
      id: d.id,
      connection: noUplink ? MemberConnection.noUplink : d.connection,
      internet: internet is String ? internet : null,
    );
  }

  bool get connected => running && _tunnel != null;
  // A session owns the network before the interface exists. Older services
  // can only report the matching address once the tunnel has appeared.
  bool get managedElsewhere => json['session_active'] == true || (!running && _tunnel != null);

  /// This network's own interface; other software may run the same engine.
  Map<String, dynamic>? get _tunnel {
    if (!joined) return null;
    final members = (_network!['members'] as List).cast<Map<String, dynamic>>();
    final own = members.where((m) => m['self'] == true).firstOrNull?['ip'];
    return (json['tunnels'] as List)
        .cast<Map<String, dynamic>>()
        .where((t) => t['error'] == null && (t['addresses'] as List).contains('$own/32'))
        .firstOrNull;
  }

  List<Device> _devices() {
    final active = running ? _tunnel : null;
    final peers = (active?['peers'] as List? ?? []).cast<Map<String, dynamic>>();
    final list = [
      for (final m in (_network?['members'] as List? ?? []).cast<Map<String, dynamic>>())
        Device(m, peers.where((p) => (p['allowed_ips'] as List).contains('${m['ip']}/32')).firstOrNull),
    ];
    return [...list.where((d) => d.self), ...list.where((d) => !d.self)];
  }
}

/// The object of a reply. Programs before api 1 may print messages above it.
Map<String, dynamic>? readObject(String text) {
  for (final start in RegExp(r'^[ \t]*\{', multiLine: true).allMatches(text)) {
    try {
      final json = jsonDecode(text.substring(start.start)) as Map<String, dynamic>;
      if (json.containsKey('api') && text.substring(0, start.start).trim().isNotEmpty) return null;
      return json;
    } on FormatException {
      continue;
    }
  }
  return null;
}

/// Only publish a complete successful snapshot. A future API may have a
/// different schema, so it is recognized before reading any version-1 field.
Status? readStatus(Result result) {
  if (!result.ok) return null;
  final json = readObject(result.text);
  if (json == null) return null;
  final api = json.containsKey('api') ? json['api'] : 1;
  if (api is! int || api < 1) return null;
  final s = Status(json);
  if (api > 1) return s;
  if (json['version'] is! String || s.version.isEmpty || json['running'] is! bool ||
      (json.containsKey('session_active') && json['session_active'] is! bool) ||
      !json.containsKey('network') || json['tunnels'] is! List) {
    return null;
  }
  final network = json['network'];
  if (network != null) {
    if (network is! Map || network['network'] is! String || network['members'] is! List ||
        network['admin'] is! bool || network['exit'] is! String) {
      return null;
    }
    final members = network['members'] as List;
    if (!members.every((m) => m is Map && m['self'] is bool && m['id'] is String &&
        m['ip'] is String && m['exit'] is bool && (m['subnet'] == null || m['subnet'] is String)) ||
        members.where((m) => m['self'] == true).length != 1) {
      return null;
    }
  }
  for (final tunnel in json['tunnels'] as List) {
    if (tunnel is! Map) return null;
    if (tunnel['error'] != null) continue;
    if (tunnel['addresses'] is! List || tunnel['peers'] is! List) return null;
    for (final peer in tunnel['peers'] as List) {
      if (peer is! Map || peer['allowed_ips'] is! List) return null;
      for (final key in ['rx_bytes', 'tx_bytes', 'last_handshake_time_sec']) {
        if (peer[key] != null && peer[key] is! int) return null;
      }
      final paths = peer['paths'];
      if (paths != null && (paths is! List || paths.any((p) =>
          p is! Map || (p['rtt_usec'] != null && p['rtt_usec'] is! int)))) {
        return null;
      }
    }
  }
  // A failed read of our tunnel is not evidence of disconnection. Other
  // interfaces may still provide a complete view of this network.
  if (s.running && s.joined && !s.connected &&
      (json['tunnels'] as List).any((t) => t['error'] != null)) {
    return null;
  }
  return s;
}

bool isNewer(String? bundled, String? installed) {
  final (a, b) = (int.tryParse(bundled ?? ''), int.tryParse(installed ?? ''));
  return a != null && b != null && a > b;
}

/// A finished command: its exit code and everything it printed.
class Result {
  Result(this.code, this.text);
  final int code;
  final String text;
  bool get ok => code == 0;
  bool get wrongPassphrase => text.contains('incorrect passphrase');
}

/// A running command. Closing it stops the command.
class Command {
  Command._(this.stop, this.lines, this.result);
  final VoidCallback stop;
  final Stream<String> lines;
  final Future<Result> result;
}

/// The xtrim programs, reached through the socket that "xtrim install" sets up.
class Service extends ChangeNotifier {
  Service({String? socket, this.host = const MethodChannel('xtrim/host')})
      : socket = socket ?? (kIsWeb ? '' : Platform.environment['XTRIM_SOCKET'] ?? '/var/run/xtrim.sock');

  final String socket;
  final MethodChannel host;
  Status? _status;
  Status? get status => _status;
  final _learned = <String, String>{};
  String? _network;
  set status(Status? value) {
    _status = value;
    if (value == null || value.api != 1) return;
    if (value.network != _network) _learned.clear();
    _network = value.network;
    final members = {for (final d in value.devices) d.id};
    _learned.removeWhere((id, _) => !members.contains(id));
    for (final d in value.devices) {
      final name = d.reportedName;
      if (!d.self && name != null) _learned[d.id] = name;
    }
  }
  bool installed = true;
  bool loaded = false;
  bool busy = false;

  /// What the switch was last moved to, while the programs carry it out.
  bool? target;
  String? _bundled;
  Map<String, String> names = {};
  String computer = 'Mac';
  Timer? _timer;
  bool _polling = false;
  static const _interval = Duration(seconds: 3);
  int _reading = 0;

  /// Received and sent, in KB/s, between the last two readings.
  ({double down, double up})? rate;
  ({DateTime at, int received, int sent})? _sample;

  /// Whether this app brings newer programs. Another app may have installed newer ones than these.
  bool get outdated => ready && isNewer(_bundled, status?.version);

  /// Whether the programs speak a contract this app does not know.
  bool get unknown => (status?.api ?? 1) > 1;
  bool get managedElsewhere => !unknown && (status?.managedElsewhere ?? false);
  bool get ready => loaded && installed && status != null && !unknown && !managedElsewhere;
  bool get unavailable => loaded && installed && status == null;

  Future<void> start() async {
    _polling = true;
    computer = await host.invokeMethod<String>('computer') ?? computer;
    names = (await host.invokeMapMethod<String, String>('names')) ?? {};
    if (kIsWeb) {
      _bundled = await host.invokeMethod<String>('version');
    } else {
      try {
        final version = await Process.run('${await _programs()}/xtrim', ['version']);
        _bundled = (version.stdout as String).split(' ').elementAtOrNull(1);
      } on ProcessException {
        _bundled = null; // a development run without the programs
      }
    }
    if (_polling) await refresh();
  }

  @override
  void dispose() {
    _polling = false;
    _reading++;
    _timer?.cancel();
    super.dispose();
  }

  Future<String> _programs() async => await host.invokeMethod<String>('programs') ?? '';

  String? nameOf(Device d) => names[d.id] ?? (d.self ? computer : d.reportedName ?? _learned[d.id]);

  Future<void> rename(Device d, String name) async {
    name.isEmpty ? names.remove(d.id) : names[d.id] = name;
    await host.invokeMethod('rename', {'key': d.id, 'value': name.isEmpty ? null : name});
    notifyListeners();
  }

  int _sequence = 0;

  // Windows uses one cancellable child per command. Keep invitations streaming
  // while polling state independently, as with the Unix socket.
  Command _windows(String verb, String secret) {
    final id = ++_sequence;
    final channel = MethodChannel('xtrim/lines/$id');
    final lines = StreamController<String>.broadcast();
    channel.setMethodCallHandler((call) async => lines.add(call.arguments as String));
    Future<Result> execute() async {
      try {
        final reply = await host.invokeMapMethod<String, dynamic>('execute', {
          'verb': verb, 'secret': secret, 'id': id,
        });
        return Result(reply!['code'] as int, reply['text'] as String);
      } on PlatformException {
        return Result(1, '');
      } finally {
        channel.setMethodCallHandler(null);
        lines.close();
      }
    }
    return Command._(() => host.invokeMethod<void>('stop', id).ignore(), lines.stream, execute());
  }

  Future<Command> open(String verb, [String secret = '']) async {
    if (kIsWeb) {
      if (verb != 'state' && loaded && !ready) throw const SocketException('State unavailable');
      return _windows(verb, secret);
    }
    final link = await Socket.connect(InternetAddress(socket, type: InternetAddressType.unix), 0, timeout: _interval);
    if (verb != 'state' && loaded && !ready) {
      link.destroy();
      throw const SocketException('State unavailable');
    }
    link.write('$verb\n$secret\n');
    final lines = StreamController<String>.broadcast();
    final done = Completer<Result>();
    final text = StringBuffer();
    var last = '';
    var failed = false;
    link.cast<List<int>>().transform(const Utf8Decoder(allowMalformed: true)).transform(const LineSplitter()).listen(
      (line) {
        if (last.isNotEmpty) text.writeln(last);
        last = line;
        lines.add(line);
      },
      onError: (Object _) => failed = true,
      onDone: () {
        final code = RegExp(r'^exit (\d+)$').firstMatch(last)?.group(1);
        if (code == null && last.isNotEmpty) text.writeln(last);
        done.complete(Result(failed ? 1 : int.tryParse(code ?? '') ?? 1, text.toString()));
        lines.close();
        link.destroy();
      },
    );
    return Command._(link.destroy, lines.stream, done.future);
  }

  Future<Result> run(String verb, [String secret = '']) async {
    try {
      return await (await open(verb, secret)).result;
    } on SocketException catch (e) {
      return Result(1, e.message);
    }
  }

  Future<void> refresh() async {
    _timer?.cancel();
    final reading = ++_reading;
    Status? next;
    var missing = false;
    try {
      final command = await open('state');
      final result = await command.result.timeout(_interval, onTimeout: () {
        command.stop();
        return Result(1, '');
      });
      missing = kIsWeb && result.code == -2;
      next = readStatus(result);
    } on SocketException catch (e) {
      // Only ENOENT means there is no installation socket. Busy, denied,
      // interrupted and malformed replies must never offer to reinstall.
      missing = e.osError?.errorCode == 2;
    }
    if (reading != _reading) return;
    installed = !missing;
    loaded = true;
    status = next;
    _measure();
    // Start the next interval only after this reading has completed or timed out.
    if (_polling) _timer = Timer(_interval, refresh);
    notifyListeners();
  }

  void _measure() {
    final s = status;
    if (s == null || unknown || !s.connected) {
      rate = null;
      _sample = null;
      return;
    }
    final now = (
      at: DateTime.now(),
      received: s.devices.fold<int>(0, (n, d) => n + d.received),
      sent: s.devices.fold<int>(0, (n, d) => n + d.sent),
    );
    final last = _sample;
    final ms = last == null ? 0 : now.at.difference(last.at).inMilliseconds;
    if (last == null || now.received < last.received || now.sent < last.sent) {
      rate = null;
    } else if (ms > 0) {
      rate = (down: (now.received - last.received) / ms, up: (now.sent - last.sent) / ms);
    }
    _sample = now;
  }

  Future<Result> act(String verb, [String secret = '']) async {
    if (!ready) return Result(1, '');
    busy = true;
    notifyListeners();
    final result = await run(verb, secret);
    await refresh();
    busy = false;
    notifyListeners();
    return result;
  }

  Future<Result> toggle() async {
    if (!ready) return Result(1, '');
    final on = target = !(status?.running ?? false);
    final result = await act(on ? 'up' : 'down');
    target = null;
    notifyListeners();
    return result;
  }

  /// macOS asks for the administrator password itself.
  Future<Result> install() async {
    if (!loaded || (installed && !outdated)) return Result(1, '');
    if (kIsWeb) {
      final result = await _windows('install', '').result;
      await refresh();
      return result;
    }
    final run = await Process.run('/usr/bin/osascript', [
      '-e', 'on run argv',
      '-e', 'do shell script quoted form of (item 1 of argv) & " install 2>&1" with administrator privileges',
      '-e', 'end run',
      '${await _programs()}/xtrim',
    ]);
    for (var i = 0; i < 10; i++) {
      await refresh();
      if (unknown || (ready && !outdated)) break;
      await Future<void>.delayed(const Duration(milliseconds: 300));
    }
    return Result(run.exitCode, '${run.stdout}${run.stderr}');
  }

  /// The passphrase is random and kept in the keychain, saved before the network exists.
  Future<Result> create() async {
    if (!ready) return Result(1, '');
    final random = Random.secure();
    final secret = base64Url.encode(List.generate(24, (_) => random.nextInt(256)));
    if (await host.invokeMethod<bool>('keep', {'key': 'new', 'value': secret}) != true) {
      return Result(1, 'The keychain refused to save the passphrase.');
    }
    final result = await act('create', secret);
    if (ready && status!.joined) await keep(secret);
    return result;
  }

  Future<String?> secret() async {
    if (!ready || !status!.joined) return null;
    return await host.invokeMethod<String>('secret', {'key': status!.network}) ??
        await host.invokeMethod<String>('secret', {'key': 'new'});
  }

  Future<void> keep(String secret) async {
    if (ready && status!.joined) await host.invokeMethod('keep', {'key': status!.network, 'value': secret});
  }

  void menu(Map<String, Object?> state) => host.invokeMethod<void>('menu', state).ignore();
}
