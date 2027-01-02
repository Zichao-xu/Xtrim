// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:async';

import 'package:xtrim_ui/connection.dart';
import 'package:xtrim_ui/exit_score.dart';
import 'package:xtrim_ui/frame.dart';
import 'package:xtrim_ui/look.dart';
import 'package:xtrim_ui/stage.dart';
import 'package:flutter/material.dart';
import 'package:flutter/foundation.dart' show kIsWeb;
import 'package:flutter/services.dart';
import 'package:flutter_localizations/flutter_localizations.dart';

import 'service.dart';
import 'motion_mac.dart' if (dart.library.js_interop) 'motion_web.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  await loadLook();
  final service = Service();
  runApp(XtrimApp(service: service));
  service.start();
}

/// Chinese or English, by the system language.
String t(String zh, String en) => WidgetsBinding.instance.platformDispatcher.locale.languageCode == 'zh' ? zh : en;

/// The program prints an invitation as one long line of hexadecimal digits.
/// The shortest, without a public address or a helper, has 192 characters.
final inviteCode = RegExp(r'^4158493[6-9][0-9a-f]{184,}$');


class XtrimApp extends StatelessWidget {
  const XtrimApp({super.key, required this.service});
  final Service service;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([plainLook, background]),
    builder: (context, _) => MaterialApp(
    title: 'Xtrim',
    debugShowCheckedModeBanner: false,
    themeMode: appearanceMode,
    theme: currentAppearance(Brightness.light),
    darkTheme: currentAppearance(Brightness.dark),
    localizationsDelegates: GlobalMaterialLocalizations.delegates,
    supportedLocales: const [Locale('en'), Locale('zh')],
    // The window has no title bar, only its buttons at the top left.
    builder: (context, child) => MediaQuery(
      data: MediaQuery.of(context).copyWith(padding: const EdgeInsets.only(top: kIsWeb ? 0 : 28)),
      child: Stage(motion: desktopMotion, child: child!),
    ),
    home: Home(service: service),
    ),
  );
}

class Home extends StatefulWidget {
  const Home({super.key, required this.service});
  final Service service;

  @override
  State<Home> createState() => _HomeState();
}

class _HomeState extends State<Home> {
  Service get service => widget.service;
  final _network = GlobalKey<_NetworkPageState>();
  (String, String)? _reported;
  bool _notified = false;
  DialogRoute<void>? _alert;

  @override
  void initState() {
    super.initState();
    service.addListener(_changed);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (mounted) _checkExit();
    });
    service.host.setMethodCallHandler((call) async {
      if (call.method == 'toggle' && service.ready && service.status!.joined) await service.toggle();
    });
  }

  @override
  void dispose() {
    service.host.setMethodCallHandler(null);
    service.removeListener(_changed);
    super.dispose();
  }

  void _changed() {
    setState(() {});
    final s = service.status;
    _checkExit();
    if (!service.ready) Navigator.of(context).popUntil((route) => route.isFirst);
    final ready = service.ready && s!.joined;
    service.menu({
      'on': ready && s.connected,
      'title': service.unavailable || service.managedElsewhere
          ? _retryTitle
          : service.unknown
          ? t('请更新 Xtrim', 'Update Xtrim')
          : ready ? stateText(s, service.target) : t('Xtrim 还没有设置', 'Xtrim is not set up'),
      if (ready) 'toggle': s.running ? t('断开连接', 'Disconnect') : t('连接网络', 'Connect'),
      'copy': t('点一下设备，复制它的地址', 'Click a device to copy its address'),
      'devices': [
        if (ready && s.connected && service.target == null)
          for (final d in s.devices) {
            'name': d.self || d.connection == null ? nameOf(service, d) : '${nameOf(service, d)} · ${deviceState(s, d)}',
            'ip': d.ip,
          },
      ],
      'open': t('打开 Xtrim', 'Open Xtrim'),
      'quit': t('退出（网络保持连接）', 'Quit (stays connected)'),
    });
  }

  // One warning per confirmed outage. A missing reading cannot prove
  // recovery. Keep other dialogs and active invitations intact.
  void _checkExit() {
    final s = service.ready ? service.status : null;
    final exit = s != null && s.connected ? s.gateway : null;
    final key = exit == null ? null : (s!.network, exit.id);
    final ended = service.managedElsewhere || !service.installed ||
        s != null && (key != _reported || s.exitInternet == 'online');
    // Hide stale warnings while searching, but don't repeat the same outage
    // if the exit comes back and still cannot reach the internet.
    if (_reported != null && (ended || s?.exitInternet != 'offline')) {
      if (ended) _reported = null;
      final old = _alert;
      if (old != null && old.isActive) old.navigator?.removeRoute(old);
      _alert = null;
      if (_notified) service.host.invokeMethod<void>('clearExitAlert').ignore();
      _notified = false;
    }
    if (key == null || key == _reported || service.busy || service.target != null ||
        s!.exitInternet != 'offline') {
      return;
    }
    _reported = key;
    final body = t('出口设备已连接，但暂时无法上网。你可以等待恢复，或手动选择其他出口。',
        'The exit device is connected but has no internet access. Wait for it to recover or choose another exit.');
    if (WidgetsBinding.instance.lifecycleState != AppLifecycleState.resumed) {
      _notified = true;
      service.host.invokeMethod<void>('exitAlert', {'title': _exitProblem, 'body': body}).ignore();
      return;
    }
    final inNetwork = ModalRoute.of(context)?.isCurrent == true;
    final route = _alert = DialogRoute<void>(
      context: context,
      builder: (ctx) => Sheet(
        title: _exitProblem,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Text(body),
            if (inNetwork) ...[
              const SizedBox(height: 18),
              FilledButton(
                onPressed: () {
                  Navigator.pop(ctx);
                  _network.currentState?._go(null, exits: true);
                },
                child: Text(t('查看出口', 'View exits')),
              ),
            ],
          ],
        ),
      ),
    );
    Navigator.of(context).push(route).whenComplete(() {
      if (_alert == route) _alert = null;
    });
  }

  String get _retryTitle => service.managedElsewhere
      ? t('连接由其他程序管理', 'Managed by another app')
      : t('暂时无法读取连接状态', 'Connection status unavailable');

  @override
  Widget build(BuildContext context) {
    final s = service.status;
    final joined = service.ready && s!.joined;
    final target = service.target;
    final on = joined && s.connected && target == null;
    Stage.of(context)?.show(
      on: on,
      busy: joined && !on && (s.running || target != null),
      activity: !joined ? Activity.alone : service.target != null || s.running && !s.connected
          ? Activity.starting : !on ? Activity.off : !s.devices.any((d) => !d.self && d.online)
          ? Activity.waiting : level(service.rate?.up) > level(service.rate?.down) ? Activity.send : Activity.up,
      down: service.rate?.down,
      up: service.rate?.up,
    );
    return !service.loaded
        ? const Center(child: CircularProgressIndicator(strokeWidth: 2))
        : !service.installed
        ? InstallPage(service: service)
        : service.unavailable || service.managedElsewhere
        ? Frame(
            shot: Shot.alone,
            bar: const Place('Xtrim'),
            lead: Lead(_retryTitle),
            note: service.managedElsewhere
                ? t('要用 Xtrim 控制这个网络，请先在其他程序中断开连接。', 'To use Xtrim for this network, first disconnect in the other app.')
                : t('无法确认后台服务的状态。请稍后重试。', 'Could not read the background service. Try again in a moment.'),
            plate: Step(t('重试', 'Retry'), run: service.refresh),
            rows: const [SourceLink(translate: t)],
          )
        : service.unknown
        ? const OldAppPage()
        : !joined
        ? StartPage(service: service)
        : NetworkPage(key: _network, service: service);
  }
}

Future<void> open(BuildContext context, Widget page) => Navigator.of(context).push<void>(MaterialPageRoute(builder: (_) => page));

String nameOf(Service service, Device d) => service.nameOf(d) ?? d.ip;

/// The same words as on the phone.
String stateText(Status s, [bool? target]) {
  if (target != null) return target ? t('连接中', 'Connecting') : t('断开中', 'Disconnecting');
  final others = s.devices.where((d) => !d.self);
  if (!s.running) return t('未连接', 'Not connected');
  if (!s.connected) return t('连接中', 'Connecting');
  final exit = s.gateway;
  if (s.noUplink) return _noUplink;
  if (s.exitInternet == 'offline') return _exitProblem;
  if (s.exit.isNotEmpty && exit?.online != true) {
    if (exit?.connection == MemberConnection.searching) return t('未连上出口', 'Exit unreachable');
    if (exit?.connection == MemberConnection.unknown) return _unconfirmed;
    if (exit?.path == 'recovering') return t('正在恢复出口连接', 'Reconnecting to exit');
    return t('等待出口', 'Waiting for exit');
  }
  if (others.any((d) => d.connection == MemberConnection.connected)) return _connected;
  if (others.isNotEmpty && !others.any((d) => d.online)) {
    if (others.any((d) => d.connection == MemberConnection.searching)) return t('未连上其他设备', 'Devices unreachable');
    if (others.any((d) => d.connection == MemberConnection.unknown)) return _unconfirmed;
    if (others.any((d) => d.path == 'recovering')) return t('正在恢复连接', 'Reconnecting');
    return t('等待其他设备', 'Waiting for devices');
  }
  return t('已连接', 'Connected');
}

bool isExit(Status s, Device d) => s.gateway == d;

String get _exitProblem => t('出口无法上网', 'Exit has no internet access');
String get _noUplink => t('本机没网', 'No local network');
String get _unconfirmed => t('连接待确认', 'Connection unconfirmed');
String get _connected => t('已接通', 'Connected');

String _pathLabel(Device d) => switch ((d.connection, d.path)) {
  (MemberConnection.noUplink, _) => t('本机没网', 'No network'),
  (MemberConnection.searching, _) => t('未连上', 'Unreachable'),
  (MemberConnection.unknown, _) => t('待确认', 'Unknown'),
  (_, 'direct') => t('直连', 'Direct'),
  (_, 'relay') => t('中继', 'Relayed'),
  (MemberConnection.connected, _) => _connected,
  (_, 'recovering') => t('恢复中', 'Retrying'),
  (_, 'unknown') => t('待确认', 'Unknown'),
  _ => d.online ? t('已连接', 'Connected') : t('等待连接', 'Waiting'),
};

String _exitNote(Status s) {
  final d = s.gateway;
  if (d == null) return '';
  if (s.noUplink) return t('本机没网，已保留所选出口。', 'No local network. Your exit selection is saved.');
  if (d.connection == MemberConnection.searching) return t('未连上出口设备，正在自动重试。已保留当前选择。', 'Your selected exit is unreachable. Still retrying.');
  if (d.connection == MemberConnection.unknown) return t('暂时无法确认与出口设备的连接。', 'Connection to the exit is unconfirmed.');
  if (d.connection == null && d.path == 'recovering') return t('正在恢复与出口设备的连接。', 'Reconnecting to the exit device.');
  return switch (s.exitInternet) {
    'online' => t('此出口可以上网。', 'This exit has internet access.'),
    'offline' => t('出口设备已连接，但暂时无法上网。', 'The exit is connected but has no internet access.'),
    'checking' => t('正在确认出口能否上网。', 'Checking internet access through this exit.'),
    _ => t('暂时无法确认此出口能否上网。', 'Internet access through this exit is unconfirmed.'),
  };
}

/// Runs an action and explains a failure in plain words. The program's own message is one click away.
Future<bool> attempt(BuildContext context, Future<Result> action, [String? problem]) async {
  final result = await action;
  if (result.ok || !context.mounted) return result.ok;
  if (result.text.contains('-128')) return false; // the user cancelled the password dialog
  await showSheet<void>(context, problem ?? t('没有成功', 'That did not work'), (_) => Details(result.text));
  return false;
}

Future<T?> showSheet<T>(BuildContext context, String title, WidgetBuilder body) => showDialog<T>(
  context: context,
  builder: (context) => Sheet(title: title, child: body(context)),
);

class Sheet extends StatelessWidget {
  const Sheet({super.key, required this.title, required this.child});
  final String title;
  final Widget child;

  @override
  Widget build(BuildContext context) => Dialog(
    child: ConstrainedBox(
      constraints: const BoxConstraints(maxWidth: 420),
      child: SingleChildScrollView(
        padding: const EdgeInsets.fromLTRB(22, 16, 22, 24),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Row(
              children: [
                Expanded(
                  child: Text(
                    title,
                    maxLines: 2,
                    overflow: TextOverflow.ellipsis,
                    style: const TextStyle(fontSize: 18, fontWeight: FontWeight.w600),
                  ),
                ),
                IconButton(tooltip: t('关闭', 'Close'), onPressed: () => Navigator.pop(context), icon: const Icon(Icons.close, size: 18)),
              ],
            ),
            const SizedBox(height: 16),
            child,
          ],
        ),
      ),
    ),
  );
}

class Details extends StatelessWidget {
  const Details(this.text, {super.key});
  final String text;

  @override
  Widget build(BuildContext context) => Column(
    mainAxisSize: MainAxisSize.min,
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      Text(t('请再试一次。如果还是不行，把下面的详情发给帮你排查的人。', 'Try again. If it keeps failing, share the details below with whoever helps you.')),
      ExpansionTile(
        tilePadding: EdgeInsets.zero,
        shape: const Border(),
        title: Text(t('详情', 'Details'), style: const TextStyle(fontSize: 13)),
        children: [SelectableText(text.trim().isEmpty ? '-' : text.trim(), style: const TextStyle(fontFamily: kIsWeb ? 'Roboto' : 'Menlo', fontSize: 11))],
      ),
    ],
  );
}

/// The step to take. It shows progress and cannot be taken twice.
class Step extends StatefulWidget {
  const Step(this.label, {super.key, required this.run});
  final String label;
  final Future<void> Function()? run;

  @override
  State<Step> createState() => _StepState();
}

class _StepState extends State<Step> {
  bool _busy = false;

  Future<void> _press() async {
    setState(() => _busy = true);
    await widget.run!();
    if (mounted) setState(() => _busy = false);
  }

  @override
  Widget build(BuildContext context) => Plate(widget.label, busy: _busy, onTap: widget.run == null ? null : _press);
}

class InstallPage extends StatelessWidget {
  const InstallPage({super.key, required this.service});
  final Service service;

  @override
  Widget build(BuildContext context) => Frame(
    shot: Shot.alone,
    bar: const Place('Xtrim'),
    lead: Lead(t('连接你的设备', 'Connect your devices')),
    note: kIsWeb ? t('安装 Windows 后台服务，关闭窗口后仍保持连接。', 'Install the Windows service to stay connected after closing the window.') : t('安装后台服务，让这台 Mac 保持连接。\n安装时，Mac 会请你输入登录密码。', 'Install the background service to stay connected.\nYour Mac will ask for your login password.'),
    plate: Step(t('安装', 'Install'), run: () => attempt(context, service.install())),
    rows: const [SourceLink(translate: t)],
  );
}

/// Another app brought newer programs than this app can talk to. The network keeps running.
class OldAppPage extends StatelessWidget {
  const OldAppPage({super.key});

  @override
  Widget build(BuildContext context) => Frame(
    shot: Shot.alone,
    bar: const Place('Xtrim'),
    lead: Lead(t('请更新 Xtrim', 'Update Xtrim')),
    rows: const [SourceLink(translate: t)],
    note: t('后台服务比这个 App 新。网络连接不受影响。', 'The background service is newer than this app. Your connection is not affected.'),
  );
}

Widget _gear(BuildContext context, Service service) => IconButton(
    tooltip: t('设置', 'Settings'),
    icon: Icon(Icons.settings_outlined, size: 20, color: context.muted),
    onPressed: () => open(context, SettingsPage(service: service)),
  );

class StartPage extends StatelessWidget {
  const StartPage({super.key, required this.service});
  final Service service;

  @override
  Widget build(BuildContext context) => Frame(
    shot: Shot.alone,
    bar: const Place('Xtrim'),
    tools: _gear(context, service),
    lead: Lead(t('这是第一台设备吗？', 'Is this your first device?')),
    note: t('第一台设备负责邀请其他设备。之后的设备加入它就行。', 'The first device invites the others. Every later device just joins.'),
    plate: Step(t('是，从这台开始', 'Yes, start here'), run: () => attempt(context, service.create())),
    rows: [
      if (service.outdated) _update(context, service),
      Line(
        t('不是，加入网络', 'No, join a network'),
        icon: Icons.arrow_forward_rounded,
        onTap: () => open(context, JoinPage(service: service)),
      ),
      const SourceLink(translate: t),
    ],
  );
}

Line _update(BuildContext context, Service service) => Line(
  t('后台程序需要更新', 'The background programs need an update'),
  value: t('更新', 'Update'),
  icon: Icons.arrow_forward_rounded,
  onTap: () => attempt(context, service.install()),
);

class SettingsPage extends StatelessWidget {
  const SettingsPage({super.key, required this.service});
  final Service service;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: service,
    builder: (context, _) {
      if (!service.ready) return const SizedBox.shrink();
      final s = service.status!, self = s.self;
      return Frame(
        shot: Shot.far,
        scene: Scene.settings,
        bar: Place(self == null ? 'Xtrim' : nameOf(service, self), back: true),
        lead: Lead(t('设置', 'Settings')),
        plate: self == null ? null : Plate(t('本机名称', 'Device name'), value: nameOf(service, self), icon: Icons.edit_outlined, onTap: () => rename(context, service, self)),
        rows: [
          ...appearanceRows(context, (builder) => Navigator.push(context, MaterialPageRoute<void>(builder: builder))),
          Line(t('后台版本', 'Service version'), value: s.version),
          const SourceLink(translate: t),
        ],
      );
    },
  );
}

class JoinPage extends StatefulWidget {
  const JoinPage({super.key, required this.service});
  final Service service;

  @override
  State<JoinPage> createState() => _JoinPageState();
}

class _JoinPageState extends State<JoinPage> {
  final _code = TextEditingController();
  bool get _valid => inviteCode.hasMatch(_code.text.trim());

  @override
  void dispose() {
    _code.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Frame(
    shot: Shot.alone,
    bar: const Place('Xtrim', back: true),
    lead: Lead(t('加入网络', 'Join a network')),
    note: t('在第一台设备上点“添加设备”，把那里的邀请码粘贴到这里。', 'On your first device choose “Add device”, then paste its invitation here.'),
    field: TextField(
      controller: _code,
      autofocus: true,
      maxLines: 2,
      minLines: 1,
      style: const TextStyle(fontFamily: kIsWeb ? 'Roboto' : 'Menlo', fontSize: 11),
      onChanged: (_) => setState(() {}),
      decoration: InputDecoration(
        hintText: t('邀请码', 'Invitation'),
        errorText: _code.text.trim().isEmpty || _valid ? null : t('邀请码不完整，请重新复制', 'This invitation is incomplete. Copy it again.'),
      ),
    ),
    plate: Step(
      t('加入', 'Join'),
      run: !_valid
          ? null
          : () async {
              final ok = await attempt(context, widget.service.act('join', _code.text.trim()), t('没能加入', 'Could not join'));
              if (ok && context.mounted) Navigator.pop(context);
            },
    ),
  );
}

/// The network on the left. On the right this Mac, another device, or where
/// the traffic goes out.
class NetworkPage extends StatefulWidget {
  const NetworkPage({super.key, required this.service});
  final Service service;

  @override
  State<NetworkPage> createState() => _NetworkPageState();
}

class _NetworkPageState extends State<NetworkPage> {
  Service get service => widget.service;
  bool _exits = false;
  String _search = '';
  String? _selected;

  void _go(String? id, {bool exits = false}) => setState(() {
    _selected = id;
    _exits = exits;
  });

  Future<void> _exit(Status s, Device? d) => attempt(context, service.act('exit ${d == null || isExit(s, d) ? 'off' : d.ip}'));

  Future<void> _menu(Status s, Device d, Offset at) async {
    final size = MediaQuery.sizeOf(context);
    final action = await showMenu<VoidCallback>(
      context: context,
      position: RelativeRect.fromLTRB(at.dx, at.dy, size.width - at.dx, size.height - at.dy),
      items: [
        PopupMenuItem(
          value: () => Clipboard.setData(ClipboardData(text: d.ip)),
          height: 36,
          child: Text(t('复制地址', 'Copy address')),
        ),
        if (d.canExit && !d.self && !service.busy && (isExit(s, d) || d.online))
          PopupMenuItem(value: () => _exit(s, d), height: 36, child: Text(isExit(s, d) ? t('停用出口', 'Stop using this exit') : t('设为出口节点', 'Use as exit'))),
        PopupMenuItem(value: () => rename(context, service, d), height: 36, child: Text(t('改名', 'Rename'))),
        if (s.admin && !d.self && !service.busy)
          PopupMenuItem(
            value: () => remove(context, service, d),
            height: 36,
            child: Text(t('移除设备', 'Remove device'), style: TextStyle(color: Theme.of(context).colorScheme.error)),
          ),
      ],
    );
    if (mounted) action?.call();
  }

  @override
  Widget build(BuildContext context) {
    final s = service.status!;
    if (!s.connected || service.target != null) return _off(s);
    final device = s.devices.where((d) => d.id == _selected).firstOrNull ?? s.self!;
    return ExitScoreOverlay(
      score: s.exitScore(_exitName(s, s.gateway)),
      child: _exits
          ? _exitPane(s)
          : device.self
          ? _selfPane(s, device)
          : _devicePane(s, device),
    );
  }

  Widget _bar(Status s) => Row(
    children: [
      const SizedBox(width: Frame.indent),
      MergeSemantics(
        child: Semantics(
          label: t('连接网络', 'Connect'),
          child: Switch.adaptive(
            value: service.target ?? s.running,
            activeTrackColor: context.live,
            activeThumbColor: context.thumb,
            onChanged: service.busy ? null : (_) => attempt(context, service.toggle()),
          ),
        ),
      ),
      Expanded(child: Place(nameOf(service, s.self!), state: s.connected && service.target == null ? stateText(s) : '')),
    ],
  );

  List<Widget> _notice() => [if (service.outdated) _update(context, service)];

  Widget _off(Status s) {
    final idle = !s.running && service.target == null;
    return Frame(
      shot: Shot.home,
      bar: _bar(s),
      tools: _gear(context, service),
      lead: Lead(stateText(s, service.target)),
      note: t('连接后就能访问你的其他设备。', 'Connect to reach your other devices.'),
      plate: idle
          ? Plate(t('连接网络', 'Connect'), onTap: service.busy ? null : () => attempt(context, service.toggle()))
          : Plate(t('请稍候', 'One moment'), quiet: true, busy: true, onTap: null),
      rows: _notice(),
    );
  }

  /// Every device, the same on every page.
  List<Widget> _side(Status s) {
    final find = _search.trim().toLowerCase();
    final shown = s.devices.where((d) => d.ip.contains(find) || nameOf(service, d).toLowerCase().contains(find)).toList();
    final online = s.devices.where((d) => !d.self && d.online).length;
    final suffix = s.devices.any((d) => d.connection != null) ? t('已接通', 'connected') : t('在线', 'online');
    return [
      Heading(t('网络设备', 'Devices'), value: s.devices.length > 1 ? '$online / ${s.devices.length - 1} $suffix' : ''),
      Padding(
        padding: EdgeInsets.fromLTRB(Frame.indent, 0, Frame.edge(context), 8),
        child: TextField(
          onChanged: (v) => setState(() => _search = v),
          style: const TextStyle(fontSize: 14),
          decoration: InputDecoration(
            isDense: true,
            border: InputBorder.none,
            prefixIcon: Icon(Icons.search, size: 18, color: context.muted),
            prefixIconConstraints: const BoxConstraints(minWidth: 26, minHeight: 32),
            hintText: t('搜索', 'Search'),
          ),
        ),
      ),
      for (final d in shown)
        Line(
          nameOf(service, d),
          key: ValueKey(d.id),
          text: service.nameOf(d) == null ? '' : d.ip,
          mark: d.self ? !s.noUplink : d.online,
          chosen: !_exits && (d.id == _selected || d.self && _selected == null),
          value: d.self
              ? t('本机', kIsWeb ? 'This PC' : 'This Mac')
              : isExit(s, d)
              ? d.hasReport ? "${t('出口', 'Exit')}\n${_pathLabel(d)}" : t('出口节点', 'Exit')
              : d.hasReport || !d.online
              ? _pathLabel(d)
              : d.milliseconds == null
              ? ''
              : '${d.milliseconds!.round()} ms',
          onTap: () => _go(d.id),
          onMenu: (at) => _menu(s, d, at),
        ),
      if (shown.isEmpty || (s.devices.length == 1 && find.isEmpty))
        Line(find.isNotEmpty ? t('没有找到', 'Nothing found') : t('还没有其他设备', 'No other devices yet'), on: false),
      if (s.admin)
        Line(t('添加设备', 'Add device'), icon: Icons.add_rounded, onTap: () => open(context, InvitePage(service: service)))
      else
        Line(t('要添加设备，请到第一台设备上操作。', 'Add devices on your first device.'), on: false),
    ];
  }

  Widget _selfPane(Status s, Device self) {
    final exit = s.gateway;
    return Frame(
      shot: Shot.home,
      side: _side(s),
      bar: _bar(s),
      heading: Place(nameOf(service, self), state: t('本机', kIsWeb ? 'This PC' : 'This Mac')),
      tools: _gear(context, service),
      lead: Rates((t('接收', 'In'), t('发送', 'Out')), down: service.rate?.down, up: service.rate?.up),
      note: exit?.hasReport == true || s.noUplink ? _exitNote(s) : '',
      warn: s.exitInternet == 'offline',
      plate: Plate(t('出口节点', 'Exit'), value: _exitName(s, exit), onTap: () => _go(null, exits: true)),
      rows: [..._notice(), CopyLine(label: t('网络地址', 'Address'), value: self.ip)],
    );
  }

  String _exitName(Status s, Device? exit) => s.exit.isEmpty
      ? t('不使用出口', 'Not in use')
      : exit == null
      ? t('已失效', 'Unavailable')
      : nameOf(service, exit);

  Widget _exitPane(Status s) {
    final all = s.devices.where((d) => d.canExit && !d.self).toList();
    final exit = s.gateway;
    return Frame(
      shot: Shot.out,
      side: _side(s),
      bar: _bar(s),
      heading: Place(t('出口节点', 'Exit'), back: true, onBack: () => _go(null)),
      tools: _gear(context, service),
      lead: Lead(s.exit.isEmpty ? t('不使用', 'None') : _exitName(s, exit), label: t('当前出口', 'Selected exit')),
      note: _exitNote(s),
      warn: s.exitInternet == 'offline',
      plate: Plate(
        t('不使用出口', 'No exit'),
        quiet: s.exit.isEmpty,
        icon: s.exit.isEmpty ? Icons.check_rounded : Icons.arrow_forward_rounded,
        onTap: service.busy || s.exit.isEmpty ? null : () => _exit(s, null),
      ),
      rows: [
        Heading(all.isEmpty ? t('网络里还没有能当出口的设备', 'No device in this network can be an exit yet') : t('可用出口', 'Available exits')),
        for (final d in all)
          Line(
            nameOf(service, d),
            text: service.nameOf(d) == null ? '' : d.ip,
            mark: d.online,
            on: !service.busy && (d.online || isExit(s, d)),
            value: isExit(s, d)
                ? d.hasReport ? t('已选择', 'Selected') : t('使用中', 'In use')
                : _pathLabel(d),
            icon: isExit(s, d) ? Icons.check_rounded : null,
            onTap: isExit(s, d) ? null : () => _exit(s, d),
          ),
      ],
    );
  }

  static String _size(int n) {
    var v = n.toDouble(), i = 0;
    const units = ['B', 'KB', 'MB', 'GB', 'TB'];
    while (v >= 1000 && i < units.length - 1) {
      v /= 1000;
      i++;
    }
    return '${v.toStringAsFixed(i == 0 || v >= 100 ? 0 : 1)} ${units[i]}';
  }

  Widget _devicePane(Status s, Device d) {
    final ms = d.online ? d.milliseconds : null;
    final used = isExit(s, d);
    return Frame(
      shot: Shot.close,
      side: _side(s),
      bar: _bar(s),
      heading: Place(nameOf(service, d), state: ms == null ? '' : deviceState(s, d)),
      tools: _gear(context, service),
      lead: ms == null ? Lead(deviceState(s, d)) : Lead('${ms.round()}', label: t('往返延迟', 'Round trip'), unit: t('毫秒', 'ms')),
      note: used ? _exitNote(s) : '',
      warn: used && s.exitInternet == 'offline',
      plate: CopyPlate(key: ValueKey(d.id), label: t('网络地址', 'Address'), value: d.ip),
      rows: [
        if (d.canExit)
          Line(
            used ? t('停用出口', 'Stop using this exit') : t('设为出口节点', 'Use as exit'),
            text: used ? '' : t('本机将通过该设备上网。', 'This computer will reach the internet through it.'),
            icon: Icons.arrow_forward_rounded,
            on: !service.busy && (used || d.online),
            onTap: () => _exit(s, d),
          ),
        if (d.subnet != null)
          Line(
            t('局域网 ${d.subnet}', 'Local network ${d.subnet}'),
            text: d.subnetLocal
                ? t('当前网络也用这个网段，因此直接走本地网络。如果不在家，请换用其他网络再访问。', 'The current network uses the same range, so traffic stays local. If you are away from home, switch to another network.')
                : d.online
                ? t('可直接输入这个网段里设备的局域网 IP 访问。', 'Reach devices there by their local IP address.')
                : t('连接恢复后，可直接输入局域网 IP 访问。', 'When connected, reach devices there by their local IP address.'),
            value: d.subnetLocal
                ? t('走本地', 'Local')
                : d.online
                ? t('可访问', 'Reachable')
                : _pathLabel(d),
          ),
        if (d.peer != null) ...[
          Line(t('已接收', 'Received'), value: _size(d.received)),
          Line(t('已发送', 'Sent'), value: _size(d.sent)),
        ],
        Line(t('改名', 'Rename'), icon: Icons.edit_outlined, onTap: () => rename(context, service, d)),
        if (s.admin) Line(t('移除设备', 'Remove device'), danger: !service.busy, on: !service.busy, onTap: () => remove(context, service, d)),
      ],
    );
  }
}

String deviceState(Status s, Device d) => isExit(s, d)
    ? t('出口 · ${_pathLabel(d)}', 'Exit · ${_pathLabel(d)}')
    : _pathLabel(d);

Future<void> rename(BuildContext context, Service service, Device device) async {
  final name = await showSheet<String>(context, t('设备名称', 'Device name'), (_) => NameForm(name: service.nameOf(device) ?? ''));
  if (name != null) await service.rename(device, name);
}

Future<void> remove(BuildContext context, Service service, Device device) async {
  final sure = await showSheet<bool>(
    context,
    t('移除“${nameOf(service, device)}”？', 'Remove “${nameOf(service, device)}”?'),
    (context) => Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Text(t('它会立刻断开。以后要再用，需要重新添加。', 'It disconnects at once. To use it again, add it again.')),
        const SizedBox(height: 18),
        FilledButton(onPressed: () => Navigator.pop(context, true), child: Text(t('移除', 'Remove'))),
      ],
    ),
  );
  if (sure != true || !context.mounted) return;
  final secret = await unlock(context, service);
  if (secret == null || !context.mounted) return;
  await attempt(context, service.act('revoke ${device.ip}', secret));
}

/// One field and one button. Returns what was typed.
class NameForm extends StatefulWidget {
  const NameForm({super.key, this.name = '', this.secret = false});
  final String name;
  final bool secret;

  @override
  State<NameForm> createState() => _NameFormState();
}

class _NameFormState extends State<NameForm> {
  late final _field = TextEditingController(text: widget.name);

  @override
  void dispose() {
    _field.dispose();
    super.dispose();
  }

  void _done() => Navigator.pop(context, widget.secret ? _field.text : _field.text.trim());

  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      TextField(
        controller: _field,
        autofocus: true,
        obscureText: widget.secret,
        inputFormatters: [LengthLimitingTextInputFormatter(widget.secret ? 256 : 40)],
        onSubmitted: (_) => _done(),
        decoration: InputDecoration(
          border: const OutlineInputBorder(),
          helperText: widget.secret ? t('建立这个网络时设置的口令', 'The passphrase chosen when this network was made') : t('只在本机显示', 'Shown on this computer only'),
        ),
      ),
      const SizedBox(height: 16),
      FilledButton(onPressed: _done, child: Text(widget.secret ? t('继续', 'Continue') : t('保存', 'Save'))),
    ],
  );
}

/// Copies, and says so for two seconds.
mixin _Copies<T extends StatefulWidget> on State<T> {
  bool copied = false;

  Future<void> copy(String value) async {
    await Clipboard.setData(ClipboardData(text: value));
    if (!mounted) return;
    setState(() => copied = true);
    await Future<void>.delayed(const Duration(seconds: 2));
    if (mounted) setState(() => copied = false);
  }
}

class CopyPlate extends StatefulWidget {
  const CopyPlate({super.key, this.label = '', required this.value, this.text});
  final String label, value;

  /// Shown in place of a value too long to read.
  final String? text;

  @override
  State<CopyPlate> createState() => _CopyPlateState();
}

class _CopyPlateState extends State<CopyPlate> with _Copies {
  @override
  Widget build(BuildContext context) => Plate(
    widget.text ?? widget.value,
    value: copied ? t('已复制', 'Copied') : widget.label,
    icon: copied ? Icons.check_rounded : Icons.copy_rounded,
    onTap: () => copy(widget.value),
  );
}

/// A value that is copied by clicking it.
class CopyLine extends StatefulWidget {
  const CopyLine({super.key, required this.label, required this.value});
  final String label, value;

  @override
  State<CopyLine> createState() => _CopyLineState();
}

class _CopyLineState extends State<CopyLine> with _Copies {
  @override
  Widget build(BuildContext context) => Line(
    widget.value,
    text: copied ? t('已复制', 'Copied') : widget.label,
    icon: copied ? Icons.check_rounded : Icons.copy_rounded,
    onTap: () => copy(widget.value),
  );
}

/// The network's passphrase from the keychain, or from the user for a network made elsewhere.
Future<String?> unlock(BuildContext context, Service service, {bool ask = false}) async {
  final known = ask ? null : await service.secret();
  if (known != null || !context.mounted) return known;
  return showSheet<String>(context, t('输入网络口令', 'Network passphrase'), (_) => const NameForm(secret: true));
}

class InvitePage extends StatefulWidget {
  const InvitePage({super.key, required this.service});
  final Service service;

  @override
  State<InvitePage> createState() => _InvitePageState();
}

class _InvitePageState extends State<InvitePage> {
  Command? _command;
  String? _code;
  Result? _failed;
  bool _added = false;

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addPostFrameCallback((_) => _start());
  }

  @override
  void dispose() {
    _command?.stop(); // leaving the page withdraws the invitation
    super.dispose();
  }

  Future<void> _start({bool ask = false}) async {
    setState(() {
      _failed = null;
      _code = null;
    });
    final secret = await unlock(context, widget.service, ask: ask);
    if (!mounted) return;
    if (secret == null) return Navigator.pop(context);
    final Command command;
    try {
      command = await widget.service.open('invite', secret);
    } on Exception catch (e) {
      if (mounted) setState(() => _failed = Result(1, '$e'));
      return;
    }
    if (!mounted) return command.stop();
    _command = command;
    command.lines.listen((line) {
      if (mounted && inviteCode.hasMatch(line)) setState(() => _code = line);
    });
    final result = await command.result;
    if (!mounted) return;
    if (result.wrongPassphrase) return _start(ask: true);
    if (result.ok) {
      await widget.service.keep(secret);
      await widget.service.refresh();
    }
    if (mounted) setState(() => result.ok ? _added = true : _failed = result);
  }

  Widget _page(Widget lead, String note, Widget? plate, [List<Widget> rows = const []]) => Frame(
    shot: Shot.home,
    bar: Place(nameOf(widget.service, widget.service.status!.self!), back: true),
    lead: lead,
    note: note,
    plate: plate,
    rows: rows,
  );

  @override
  Widget build(BuildContext context) {
    if (!widget.service.ready || widget.service.status!.self == null) return const SizedBox.shrink();
    final failed = _failed, code = _code;
    if (_added) {
      return _page(Lead(t('新设备已经加入。', 'The new device has joined.')), '', Plate(t('完成', 'Done'), icon: Icons.check_rounded, onTap: () => Navigator.pop(context)));
    }
    final title = Lead(t('添加设备', 'Add device'));
    if (failed != null) {
      final expired = failed.text.contains('expired');
      return _page(title, expired ? t('邀请码已过期。', 'The invitation has expired.') : '', Plate(t('重新生成', 'Make a new one'), icon: Icons.refresh_rounded, onTap: _start), [
        if (!expired) Padding(padding: EdgeInsets.fromLTRB(Frame.indent, 0, Frame.edge(context), 0), child: Details(failed.text)),
      ]);
    }
    if (code == null) return _page(title, '', Plate(t('正在准备邀请码…', 'Preparing an invitation…'), quiet: true, busy: true, onTap: null));
    return _page(
      title,
      t(
        '1. 在新设备上打开 Xtrim，选“加入网络”。\n2. 把邀请码发过去，粘贴进去。',
        '1. Open Xtrim on the new device and choose to join a network.\n2. Send it this invitation and paste it there.',
      ),
      CopyPlate(text: t('复制邀请码', 'Copy invitation'), value: code),
      [
        Line(t('只能用一次，10 分钟内有效', 'It works once, for 10 minutes'), text: t('请只发给自己的设备，并停在这一页。', 'Send it only to your own device and stay on this page.')),
      ],
    );
  }
}
