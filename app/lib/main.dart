import 'dart:async';

import 'package:axis/main.dart' show LinkStage, appearance, cut;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_localizations/flutter_localizations.dart';

import 'service.dart';

void main() {
  WidgetsFlutterBinding.ensureInitialized();
  final service = Service();
  runApp(XtrimApp(service: service));
  service.start();
}

/// Chinese or English, by the system language.
String t(String zh, String en) => WidgetsBinding.instance.platformDispatcher.locale.languageCode == 'zh' ? zh : en;

/// The program prints an invitation as one long line of hexadecimal digits.
final inviteCode = RegExp(r'^[0-9a-f]{200,}$');

const _digits = [FontFeature.tabularFigures()];

extension on BuildContext {
  Color get ink => Theme.of(this).colorScheme.onSurface;
  Color get muted => ink.withValues(alpha: .66);
}

class XtrimApp extends StatelessWidget {
  const XtrimApp({super.key, required this.service});
  final Service service;

  @override
  Widget build(BuildContext context) => MaterialApp(
    title: 'Xtrim',
    debugShowCheckedModeBanner: false,
    theme: appearance(Brightness.light),
    darkTheme: appearance(Brightness.dark),
    localizationsDelegates: GlobalMaterialLocalizations.delegates,
    supportedLocales: const [Locale('en'), Locale('zh')],
    home: Home(service: service),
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

  @override
  void initState() {
    super.initState();
    service.addListener(_changed);
    service.host.setMethodCallHandler((call) async {
      if (call.method == 'toggle') await service.toggle();
    });
  }

  @override
  void dispose() {
    service.removeListener(_changed);
    super.dispose();
  }

  void _changed() {
    setState(() {});
    final s = service.status;
    final ready = service.installed && (s?.joined ?? false);
    service.menu({
      'on': ready && s!.connected,
      'title': ready ? stateText(s!) : t('Xtrim 还没有设置', 'Xtrim is not set up'),
      if (ready) 'toggle': s!.running ? t('断开连接', 'Disconnect') : t('连接网络', 'Connect'),
      'copy': t('点一下设备，复制它的地址', 'Click a device to copy its address'),
      'devices': [
        if (ready && s!.connected && service.target == null)
          for (final d in s.devices) {'name': nameOf(service, d), 'ip': d.ip},
      ],
      'open': t('打开 Xtrim', 'Open Xtrim'),
      'quit': t('退出（网络保持连接）', 'Quit (stays connected)'),
    });
  }

  /// Beside the window's own buttons: the switch, this Mac and its state.
  Widget _bar(Status s) => Row(
    children: [
      const SizedBox(width: 84),
      Transform.scale(
        scale: .8,
        child: Switch(value: service.target ?? s.running, onChanged: service.busy ? null : (_) => attempt(context, service.toggle())),
      ),
      const SizedBox(width: 6),
      Expanded(
        child: Column(
          mainAxisAlignment: MainAxisAlignment.center,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text(
              nameOf(service, s.self!),
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: const TextStyle(fontSize: 13, fontWeight: FontWeight.w600),
            ),
            Text(stateText(s, service.target), style: TextStyle(fontSize: 12, color: context.muted)),
          ],
        ),
      ),
      if (s.connected && service.target == null) const Brand(compact: true),
      const SizedBox(width: 12),
      IconButton(
        tooltip: t('设置', 'Settings'),
        icon: const Icon(Icons.settings_outlined, size: 19),
        onPressed: () => showSheet<void>(
          context,
          t('设置', 'Settings'),
          (sheet) => Column(
            children: [
              ListTile(
                leading: const Icon(Icons.computer_outlined),
                title: Text(t('本机名称', 'Device name')),
                subtitle: Text(nameOf(service, s.self!)),
                trailing: const Icon(Icons.edit_outlined),
                onTap: () {
                  Navigator.pop(sheet);
                  rename(context, service, s.self!);
                },
              ),
              ListTile(leading: const Icon(Icons.info_outline), title: Text(t('后台版本', 'Service version')), trailing: Text(s.version)),
            ],
          ),
        ),
      ),
      const SizedBox(width: 12),
    ],
  );

  @override
  Widget build(BuildContext context) {
    final s = service.status;
    final ready = service.loaded && service.installed;
    final joined = ready && s!.joined;
    return Scaffold(
      body: Column(
        children: [
          SizedBox(height: joined ? 52 : 28, child: joined ? _bar(s) : null),
          if (joined) Divider(height: 1, color: Theme.of(context).dividerColor),
          if (ready && service.outdated)
            Padding(
              padding: const EdgeInsets.fromLTRB(12, 8, 12, 8),
              child: Panel(
                child: Padding(
                  padding: const EdgeInsets.fromLTRB(16, 4, 4, 4),
                  child: Row(
                    children: [
                      Expanded(child: Text(t('后台程序需要更新', 'The background programs need an update'))),
                      TextButton(onPressed: () => attempt(context, service.install()), child: Text(t('更新', 'Update'))),
                    ],
                  ),
                ),
              ),
            ),
          Expanded(
            child: !service.loaded
                ? const Center(child: CircularProgressIndicator(strokeWidth: 2))
                : !service.installed
                ? InstallPage(service: service)
                : !joined
                ? StartPage(service: service)
                : NetworkPage(service: service),
          ),
        ],
      ),
    );
  }
}

String nameOf(Service service, Device d) => service.nameOf(d) ?? t('未命名设备', 'Unnamed device');

/// The same words as on the phone.
String stateText(Status s, [bool? target]) {
  if (target != null) return target ? t('连接中', 'Connecting') : t('断开中', 'Disconnecting');
  final others = s.devices.where((d) => !d.self);
  if (!s.running) return t('未连接', 'Not connected');
  if (!s.connected) return t('连接中', 'Connecting');
  if (s.exit.isNotEmpty && !others.any((d) => isExit(s, d) && d.online)) return t('等待出口', 'Waiting for exit');
  if (others.isNotEmpty && !others.any((d) => d.online)) return t('等待对端', 'Waiting for devices');
  return t('已连接', 'Connected');
}

bool isExit(Status s, Device d) => d.canExit && !d.self && s.exit.isNotEmpty && (s.exit == d.id || s.exit == d.ip);

/// Runs an action and explains a failure in plain words. The program's own message is one click away.
Future<bool> attempt(BuildContext context, Future<Result> action, [String? problem]) async {
  final result = await action;
  if (result.ok || !context.mounted) return result.ok;
  if (result.text.contains('-128')) return false; // the user cancelled the password dialog
  await showSheet<void>(context, problem ?? t('没有成功', 'That did not work'), (_) => Details(result.text));
  return false;
}

Future<T?> showSheet<T>(BuildContext context, String title, WidgetBuilder body, {bool dismissible = true}) => showDialog<T>(
  context: context,
  barrierDismissible: dismissible,
  builder: (context) => Sheet(title: title, child: body(context)),
);

/// The phone's sheet, as it shows on a large screen.
class Sheet extends StatelessWidget {
  const Sheet({super.key, required this.title, required this.child});
  final String title;
  final Widget child;

  @override
  Widget build(BuildContext context) => Dialog(
    shape: cut,
    backgroundColor: Theme.of(context).colorScheme.surface,
    child: ConstrainedBox(
      constraints: const BoxConstraints(maxWidth: 480),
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
                    style: const TextStyle(fontSize: 22, fontWeight: FontWeight.w700),
                  ),
                ),
                IconButton(tooltip: t('关闭', 'Close'), onPressed: () => Navigator.pop(context), icon: const Icon(Icons.close)),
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

class Panel extends StatelessWidget {
  const Panel({super.key, required this.child});
  final Widget child;

  @override
  Widget build(BuildContext context) => Material(
    color: Theme.of(context).colorScheme.surface,
    shape: BeveledRectangleBorder(
      side: BorderSide(color: context.ink.withValues(alpha: .09)),
      borderRadius: const BorderRadius.only(topRight: Radius.circular(12), bottomLeft: Radius.circular(12)),
    ),
    clipBehavior: Clip.antiAlias,
    child: child,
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
        children: [SelectableText(text.trim().isEmpty ? '-' : text.trim(), style: const TextStyle(fontFamily: 'Menlo', fontSize: 11))],
      ),
    ],
  );
}

enum Look { hero, filled, outlined }

/// A button that shows progress and cannot be pressed twice.
class Action extends StatefulWidget {
  const Action({super.key, required this.label, required this.run, this.look = Look.filled, this.icon});
  final String label;
  final Future<void> Function()? run;
  final Look look;
  final IconData? icon;

  @override
  State<Action> createState() => _ActionState();
}

class _ActionState extends State<Action> {
  bool _busy = false;

  Future<void> _press() async {
    setState(() => _busy = true);
    await widget.run!();
    if (mounted) setState(() => _busy = false);
  }

  @override
  Widget build(BuildContext context) {
    final press = _busy || widget.run == null ? null : _press;
    final hero = widget.look == Look.hero;
    final icon = _busy
        ? const SizedBox.square(dimension: 14, child: CircularProgressIndicator(strokeWidth: 2))
        : widget.icon == null
        ? null
        : Icon(widget.icon, size: hero ? 24 : 18);
    final label = Text(widget.label, style: hero ? const TextStyle(fontSize: 18, fontWeight: FontWeight.w600) : null);
    return switch (widget.look) {
      Look.hero => ElevatedButton.icon(
        style: ElevatedButton.styleFrom(
          shape: cut,
          minimumSize: const Size(0, 56),
          padding: const EdgeInsets.symmetric(horizontal: 12),
          foregroundColor: context.ink,
          backgroundColor: Colors.white.withValues(alpha: Theme.of(context).brightness == Brightness.dark ? .14 : .68),
          surfaceTintColor: Colors.transparent,
          shadowColor: Colors.black.withValues(alpha: .28),
          elevation: 4,
        ),
        onPressed: press,
        icon: icon,
        label: label,
      ),
      Look.filled => FilledButton.icon(onPressed: press, icon: icon, label: label),
      Look.outlined => OutlinedButton.icon(
        style: OutlinedButton.styleFrom(shape: cut, minimumSize: const Size(0, 48), foregroundColor: context.ink),
        onPressed: press,
        icon: icon,
        label: label,
      ),
    };
  }
}

class Brand extends StatelessWidget {
  const Brand({super.key, this.compact = false});
  final bool compact;

  @override
  Widget build(BuildContext context) => Row(
    children: [
      Image.asset(
        'assets/brand-${Theme.of(context).brightness == Brightness.dark ? 'dark' : 'light'}.png',
        package: 'axis',
        width: compact ? 32 : 44,
        height: compact ? 32 : 44,
        semanticLabel: 'Xtrim',
      ),
      SizedBox(width: compact ? 6 : 10),
      Image.asset('assets/XtrimWordmark.png', package: 'axis', height: compact ? 12 : 14, color: context.ink, excludeFromSemantics: true),
    ],
  );
}

/// One question on the stage, for the steps before there is a network.
class _Page extends StatelessWidget {
  const _Page({required this.title, required this.text, required this.children});
  final String title, text;
  final List<Widget> children;

  @override
  Widget build(BuildContext context) => Center(
    child: SingleChildScrollView(
      clipBehavior: Clip.none,
      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 24),
      child: ConstrainedBox(
        constraints: const BoxConstraints(maxWidth: 440),
        child: LinkStage(
          online: false,
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              const Brand(),
              const SizedBox(height: 28),
              Text(title, style: const TextStyle(fontSize: 32, fontWeight: FontWeight.w800)),
              const SizedBox(height: 10),
              Text(text, style: TextStyle(color: context.muted, height: 1.5)),
              const SizedBox(height: 28),
              ...children,
            ],
          ),
        ),
      ),
    ),
  );
}

class InstallPage extends StatelessWidget {
  const InstallPage({super.key, required this.service});
  final Service service;

  @override
  Widget build(BuildContext context) => _Page(
    title: t('连接你的设备', 'Connect your devices'),
    text: t('安装后台服务，让这台 Mac 保持连接。\n安装时，Mac 会请你输入登录密码。', 'Install the background service to stay connected.\nYour Mac will ask for your login password.'),
    children: [Action(look: Look.hero, icon: Icons.download_rounded, label: t('安装', 'Install'), run: () => attempt(context, service.install()))],
  );
}

class StartPage extends StatelessWidget {
  const StartPage({super.key, required this.service});
  final Service service;

  @override
  Widget build(BuildContext context) => _Page(
    title: t('这是第一台设备吗？', 'Is this your first device?'),
    text: t('第一台设备负责邀请其他设备。之后的设备加入它就行。', 'The first device invites the others. Every later device just joins.'),
    children: [
      Action(look: Look.hero, label: t('是，从这台开始', 'Yes, start here'), run: () => attempt(context, service.create())),
      const SizedBox(height: 12),
      Action(
        look: Look.outlined,
        label: t('不是，加入网络', 'No, join a network'),
        run: () async => unawaited(showSheet<void>(context, t('加入网络', 'Join a network'), (_) => JoinForm(service: service))),
      ),
    ],
  );
}

class JoinForm extends StatefulWidget {
  const JoinForm({super.key, required this.service});
  final Service service;

  @override
  State<JoinForm> createState() => _JoinFormState();
}

class _JoinFormState extends State<JoinForm> {
  final _code = TextEditingController();
  bool get _valid => inviteCode.hasMatch(_code.text.trim());

  @override
  void dispose() {
    _code.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      Text(t('在第一台设备上点“添加设备”，把那里的邀请码粘贴到这里。', 'On your first device choose “Add device”, then paste its invitation here.')),
      const SizedBox(height: 16),
      TextField(
        controller: _code,
        autofocus: true,
        maxLines: 4,
        style: const TextStyle(fontFamily: 'Menlo', fontSize: 11),
        onChanged: (_) => setState(() {}),
        decoration: InputDecoration(
          border: const OutlineInputBorder(),
          hintText: t('邀请码', 'Invitation'),
          errorText: _code.text.trim().isEmpty || _valid ? null : t('邀请码不完整，请重新复制', 'This invitation is incomplete. Copy it again.'),
        ),
      ),
      const SizedBox(height: 16),
      Action(
        label: t('加入', 'Join'),
        run: !_valid
            ? null
            : () async {
                final ok = await attempt(context, widget.service.act('join', _code.text.trim()), t('没能加入', 'Could not join'));
                if (ok && context.mounted) Navigator.pop(context);
              },
      ),
    ],
  );
}

/// Tailscale's structure in the phone's look: a bar with the switch, then
/// places, a list and the chosen device. Without a connection there is one button.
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

  void _add() => showSheet<void>(context, t('添加设备', 'Add device'), (_) => InviteForm(service: service), dismissible: false);

  void _go(bool exits, [String? id]) => setState(() {
    if (_exits != exits) _search = '';
    if (id != null || (exits && !_exits)) _selected = id;
    _exits = exits;
  });

  Future<void> _exit(Status s, Device? d) => attempt(context, service.act('exit ${d == null || isExit(s, d) ? 'off' : d.ip}'));

  Future<void> _menu(Status s, Device d, Offset at) async {
    final size = MediaQuery.sizeOf(context);
    final action = await showMenu<VoidCallback>(
      context: context,
      position: RelativeRect.fromLTRB(at.dx, at.dy, size.width - at.dx, size.height - at.dy),
      shape: cut,
      color: Theme.of(context).colorScheme.surface,
      items: [
        PopupMenuItem(
          value: () => Clipboard.setData(ClipboardData(text: d.ip)),
          height: 36,
          child: Text(t('复制地址', 'Copy address')),
        ),
        if (_exits) PopupMenuItem(value: () => _go(false, d.id), height: 36, child: Text(t('在设备里查看', 'Show in devices'))),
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
    final line = Theme.of(context).dividerColor;
    if (!s.connected || service.target != null) return _off(s);
    final devices = _exits ? s.devices.where((d) => d.canExit && !d.self).toList() : s.devices;
    final device =
        devices.where((d) => d.id == _selected).firstOrNull ?? (_exits ? devices.where((d) => isExit(s, d)).firstOrNull : null) ?? devices.firstOrNull;
    return Row(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SizedBox(
          width: 176,
          child: ColoredBox(color: Theme.of(context).colorScheme.surface, child: _places(s)),
        ),
        VerticalDivider(width: 1, color: line),
        SizedBox(width: 276, child: _list(s, devices, device)),
        VerticalDivider(width: 1, color: line),
        Expanded(
          child: device == null
              ? Center(
                  child: Padding(
                    padding: const EdgeInsets.all(24),
                    child: Text(
                      t('设备获得出口权限后，会出现在这里。', 'Devices appear here when allowed to act as exits.'),
                      textAlign: TextAlign.center,
                      style: TextStyle(color: context.muted),
                    ),
                  ),
                )
              : DevicePane(key: ValueKey(device.id), service: service, device: device, exit: () => _exit(s, device)),
        ),
      ],
    );
  }

  Widget _off(Status s) => _Page(
    title: stateText(s, service.target),
    text: nameOf(service, s.self!),
    children: [
      if (!s.running && service.target == null)
        Action(
          look: Look.hero,
          icon: Icons.power_settings_new_rounded,
          label: t('连接网络', 'Connect'),
          run: service.busy ? null : () => attempt(context, service.toggle()),
        )
      else
        const SizedBox(
          height: 56,
          child: Center(child: SizedBox.square(dimension: 20, child: CircularProgressIndicator(strokeWidth: 2))),
        ),
    ],
  );

  Widget _places(Status s) {
    final exit = s.devices.where((d) => isExit(s, d)).firstOrNull;
    Widget place(IconData icon, String label, bool exits) => Padding(
      padding: const EdgeInsets.only(bottom: 4),
      child: Pick(
        selected: _exits == exits,
        onTap: () => _go(exits, exits ? exit?.id : null),
        child: Row(
          children: [
            Icon(icon, size: 18),
            const SizedBox(width: 10),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(label, style: const TextStyle(fontWeight: FontWeight.w600)),
                  if (exits) ...[
                    const SizedBox(height: 4),
                    Text(
                      s.exit.isEmpty
                          ? t('不使用', 'None')
                          : exit == null
                          ? t('已失效', 'Unavailable')
                          : nameOf(service, exit),
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                      style: TextStyle(fontSize: 12, color: context.muted),
                    ),
                  ],
                ],
              ),
            ),
          ],
        ),
      ),
    );
    return Padding(
      padding: const EdgeInsets.fromLTRB(12, 20, 12, 16),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          place(Icons.devices_outlined, t('设备', 'Devices'), false),
          place(Icons.logout_rounded, t('出口节点', 'Exits'), true),
          const Spacer(),
          if (s.admin)
            Action(look: Look.outlined, icon: Icons.add, label: t('添加设备', 'Add device'), run: () async => _add())
          else
            Text(t('要添加设备，请到第一台设备上操作。', 'Add devices on your first device.'), style: TextStyle(fontSize: 12, color: context.muted)),
        ],
      ),
    );
  }

  Widget _list(Status s, List<Device> all, Device? chosen) {
    final find = _search.trim().toLowerCase();
    final shown = all.where((d) => d.ip.contains(find) || nameOf(service, d).toLowerCase().contains(find)).toList();
    final faint = TextStyle(fontSize: 13, color: context.muted);
    final online = s.devices.where((d) => !d.self && d.online).length;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(18, 28, 18, 16),
          child: Row(
            children: [
              Transform(
                transform: Matrix4.skewX(.45),
                child: Container(width: 9, height: 8, color: context.ink, margin: const EdgeInsets.only(left: 4)),
              ),
              const SizedBox(width: 10),
              Expanded(
                child: Text(_exits ? t('出口节点', 'Exits') : t('网络设备', 'Devices'), style: const TextStyle(fontSize: 17, fontWeight: FontWeight.w700)),
              ),
              if (!_exits && s.devices.length > 1) Text(t('$online / ${s.devices.length - 1} 在线', '$online / ${s.devices.length - 1} online'), style: faint),
            ],
          ),
        ),
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 16),
          child: TextField(
            key: ValueKey(_exits), // a new place starts with an empty search
            onChanged: (v) => setState(() => _search = v),
            style: const TextStyle(fontSize: 13),
            textAlignVertical: TextAlignVertical.center,
            decoration: InputDecoration(
              isDense: true,
              filled: true,
              fillColor: context.ink.withValues(alpha: .06),
              contentPadding: EdgeInsets.zero,
              border: OutlineInputBorder(borderRadius: BorderRadius.circular(6), borderSide: BorderSide.none),
              prefixIcon: Icon(Icons.search, size: 18, color: context.muted),
              prefixIconConstraints: const BoxConstraints(minWidth: 36, minHeight: 36),
              hintText: t('搜索', 'Search'),
            ),
          ),
        ),
        Expanded(
          child: ListView(
            padding: const EdgeInsets.fromLTRB(16, 0, 16, 16),
            children: [
              if (_exits)
                ListTile(
                  dense: true,
                  contentPadding: const EdgeInsets.symmetric(horizontal: 10),
                  title: Text(t('不使用出口', 'No exit')),
                  trailing: s.exit.isEmpty ? const Icon(Icons.check, size: 18) : null,
                  onTap: service.busy || s.exit.isEmpty ? null : () => _exit(s, null),
                ),
              for (final d in shown) _row(s, d, d.id == chosen?.id),
              if (shown.isEmpty || (!_exits && all.length == 1 && find.isEmpty))
                Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 20),
                  child: Text(
                    find.isNotEmpty
                        ? t('没有找到', 'Nothing found')
                        : _exits
                        ? t('网络里还没有能当出口的设备', 'No device in this network can be an exit yet')
                        : t('还没有其他设备', 'No other devices yet'),
                    textAlign: TextAlign.center,
                    style: faint,
                  ),
                ),
            ],
          ),
        ),
      ],
    );
  }

  Widget _row(Status s, Device d, bool chosen) {
    final on = d.self || d.online;
    final used = isExit(s, d);
    return Padding(
      padding: const EdgeInsets.only(bottom: 6),
      child: Pick(
        key: ValueKey(d.id),
        selected: chosen,
        onTap: () => setState(() => _selected = d.id),
        onMenu: (at) => _menu(s, d, at),
        hover: _exits && !service.busy && (used || d.online)
            ? IconButton(
                tooltip: used ? t('停用出口', 'Stop using this exit') : t('设为出口节点', 'Use as exit'),
                icon: Icon(used ? Icons.stop_rounded : Icons.play_arrow_rounded, size: 20),
                visualDensity: VisualDensity.compact,
                onPressed: () => _exit(s, d),
              )
            : null,
        child: Row(
          children: [
            Container(
              padding: const EdgeInsets.all(6),
              decoration: BoxDecoration(
                color: on ? context.ink.withValues(alpha: .08) : null,
                border: Border.all(color: context.ink.withValues(alpha: .16)),
                borderRadius: BorderRadius.circular(6),
              ),
              child: Icon(d.self ? Icons.laptop_mac_rounded : Icons.devices_outlined, size: 18, color: on ? context.ink : context.muted),
            ),
            const SizedBox(width: 10),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(
                    nameOf(service, d),
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                    style: TextStyle(fontSize: 15, fontWeight: FontWeight.w600, color: on ? context.ink : context.muted),
                  ),
                  const SizedBox(height: 2),
                  FittedBox(
                    fit: BoxFit.scaleDown,
                    child: Text(
                      d.ip,
                      style: TextStyle(fontSize: 13, color: context.muted, fontFeatures: _digits),
                    ),
                  ),
                ],
              ),
            ),
            if (d.self || used || !on) const SizedBox(width: 6),
            if (d.self || used || !on)
              Text(
                d.self
                    ? t('本机', 'This Mac')
                    : used
                    ? t('使用中', 'In use')
                    : t('离线', 'Offline'),
                style: TextStyle(fontSize: 12, color: context.muted),
              ),
          ],
        ),
      ),
    );
  }
}

/// A line that can be pointed at, chosen, and asked for its menu.
class Pick extends StatefulWidget {
  const Pick({super.key, required this.selected, required this.onTap, required this.child, this.onMenu, this.hover});
  final bool selected;
  final VoidCallback onTap;
  final ValueChanged<Offset>? onMenu;
  final Widget child;

  /// Shown at the end of the line while the pointer is over it.
  final Widget? hover;

  @override
  State<Pick> createState() => _PickState();
}

class _PickState extends State<Pick> {
  bool _over = false;

  @override
  Widget build(BuildContext context) => MouseRegion(
    onEnter: (_) => setState(() => _over = true),
    onExit: (_) => setState(() => _over = false),
    child: Material(
      color: !widget.selected
          ? Colors.transparent
          : widget.onMenu == null
          ? context.ink.withValues(alpha: .09)
          : Theme.of(context).colorScheme.surface,
      shape: widget.selected && widget.onMenu != null ? cut.copyWith(side: BorderSide(color: context.ink.withValues(alpha: .24))) : cut,
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: widget.onTap,
        onSecondaryTapUp: widget.onMenu == null ? null : (e) => widget.onMenu!(e.globalPosition),
        child: ConstrainedBox(
          constraints: BoxConstraints(minHeight: widget.onMenu == null ? 42 : 64),
          child: Padding(
            padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
            child: Row(
              children: [
                Expanded(child: widget.child),
                if (_over && widget.hover != null) widget.hover!,
              ],
            ),
          ),
        ),
      ),
    ),
  );
}

String deviceState(Status s, Device d) => !d.online
    ? t('未连接', 'Not connected')
    : isExit(s, d)
    ? t('出口节点', 'Exit')
    : t('已连接', 'Connected');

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

/// Use the phone's connection stage for every device. Rates belong to this Mac, totals to peers.
class DevicePane extends StatelessWidget {
  const DevicePane({super.key, required this.service, required this.device, required this.exit});
  final Service service;
  final Device device;
  final Future<void> Function() exit;

  static String _size(int n) {
    var v = n.toDouble(), i = 0;
    const units = ['B', 'KB', 'MB', 'GB', 'TB'];
    while (v >= 1000 && i < units.length - 1) {
      v /= 1000;
      i++;
    }
    return '${v.toStringAsFixed(i == 0 || v >= 100 ? 0 : 1)} ${units[i]}';
  }

  static String _rate(double? value) => value == null ? '—' : '${value.toStringAsFixed(1)} KB/s';

  @override
  Widget build(BuildContext context) {
    final s = service.status!;
    final ms = device.milliseconds;
    final used = isExit(s, device);
    final title = device.self ? stateText(s) : deviceState(s, device);
    final status = device.self ? s.connected : device.online;
    final divider = Theme.of(context).dividerColor;
    Widget reading(IconData icon, String label, String value) => Expanded(
      child: Padding(
        padding: const EdgeInsets.all(16),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(
              children: [
                Icon(icon, size: 15, color: context.muted),
                const SizedBox(width: 6),
                Text(label, style: TextStyle(color: context.muted, fontSize: 13)),
              ],
            ),
            const SizedBox(height: 8),
            FittedBox(
              fit: BoxFit.scaleDown,
              child: Text(
                value,
                style: const TextStyle(fontFeatures: _digits, fontSize: 21, fontWeight: FontWeight.w600),
              ),
            ),
          ],
        ),
      ),
    );
    return SingleChildScrollView(
      padding: const EdgeInsets.fromLTRB(24, 20, 16, 20),
      child: Center(
        child: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 560),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              LinkStage(
                online: status,
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Row(
                      children: [
                        Flexible(
                          child: Text(
                            nameOf(service, device),
                            maxLines: 1,
                            overflow: TextOverflow.ellipsis,
                            style: const TextStyle(fontSize: 17, fontWeight: FontWeight.w700),
                          ),
                        ),
                        IconButton(
                          tooltip: t('改名', 'Rename'),
                          icon: Icon(Icons.edit_outlined, size: 16, color: context.muted),
                          onPressed: () => rename(context, service, device),
                        ),
                      ],
                    ),
                    const SizedBox(height: 8),
                    Text(title, style: const TextStyle(fontSize: 32, fontWeight: FontWeight.w800)),
                    CopyLine(value: device.ip),
                    const SizedBox(height: 20),
                  ],
                ),
              ),
              const SizedBox(height: 12),
              Panel(
                child: Column(
                  children: [
                    if (device.self || device.peer != null)
                      Row(
                        children: [
                          reading(
                            Icons.south_west_rounded,
                            device.self ? t('接收', 'In') : t('已接收', 'Received'),
                            device.self ? _rate(service.rate?.down) : _size(device.received),
                          ),
                          Container(width: 1, height: 44, color: divider),
                          reading(
                            Icons.north_east_rounded,
                            device.self ? t('发送', 'Out') : t('已发送', 'Sent'),
                            device.self ? _rate(service.rate?.up) : _size(device.sent),
                          ),
                        ],
                      ),
                    if (!device.self) ...[
                      if (device.peer != null) Divider(height: 1, indent: 16, endIndent: 16, color: divider),
                      Padding(
                        padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 12),
                        child: Row(
                          children: [
                            Icon(Icons.swap_horiz_rounded, size: 16, color: context.muted),
                            const SizedBox(width: 6),
                            Expanded(
                              child: Text(t('往返延迟', 'Round trip'), style: TextStyle(color: context.muted, fontSize: 13)),
                            ),
                            Text(
                              device.online && ms != null ? t('${ms.round()} 毫秒', '${ms.round()} ms') : t('暂无', 'None yet'),
                              style: const TextStyle(fontFeatures: _digits, fontWeight: FontWeight.w600),
                            ),
                          ],
                        ),
                      ),
                    ],
                  ],
                ),
              ),
              if (device.canExit && !device.self) ...[
                const SizedBox(height: 20),
                Action(
                  look: used ? Look.outlined : Look.filled,
                  icon: used ? Icons.stop_rounded : Icons.play_arrow_rounded,
                  label: used ? t('停用出口', 'Stop using this exit') : t('设为出口节点', 'Use as exit'),
                  run: !service.busy && (used || device.online) ? exit : null,
                ),
                const SizedBox(height: 8),
                Text(
                  used
                      ? t('停用后，这台 Mac 将恢复使用本地网络上网。', 'Stop using this exit to go back to the local internet connection.')
                      : device.online
                      ? t('这台 Mac 将通过该设备上网。', 'This Mac will use this device for internet access.')
                      : t('设备上线后才能设为出口。', 'This device needs to be online to act as an exit.'),
                  style: TextStyle(fontSize: 13, color: context.muted),
                ),
              ],
              if (s.admin && !device.self) ...[
                const SizedBox(height: 20),
                Align(
                  alignment: Alignment.centerLeft,
                  child: TextButton(
                    style: TextButton.styleFrom(shape: cut, foregroundColor: context.muted, padding: EdgeInsets.zero),
                    onPressed: service.busy ? null : () => remove(context, service, device),
                    child: Text(t('移除设备', 'Remove device')),
                  ),
                ),
              ],
            ],
          ),
        ),
      ),
    );
  }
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
          helperText: widget.secret ? t('建立这个网络时设置的口令', 'The passphrase chosen when this network was made') : t('只在这台 Mac 上显示', 'Shown on this Mac only'),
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

class CopyButton extends StatefulWidget {
  const CopyButton(this.value, {super.key, required this.label});
  final String value, label;

  @override
  State<CopyButton> createState() => _CopyButtonState();
}

class _CopyButtonState extends State<CopyButton> with _Copies {
  @override
  Widget build(BuildContext context) => FilledButton.icon(
    onPressed: () => copy(widget.value),
    icon: Icon(copied ? Icons.check : Icons.content_copy_rounded, size: 18),
    label: Text(copied ? t('已复制', 'Copied') : widget.label),
  );
}

/// A value that is copied by clicking it.
class CopyLine extends StatefulWidget {
  const CopyLine({super.key, required this.value});
  final String value;
  @override
  State<CopyLine> createState() => _CopyLineState();
}

class _CopyLineState extends State<CopyLine> with _Copies {
  @override
  Widget build(BuildContext context) => TextButton.icon(
    style: TextButton.styleFrom(padding: EdgeInsets.zero, foregroundColor: context.muted),
    iconAlignment: IconAlignment.end,
    onPressed: () => copy(widget.value),
    icon: Icon(copied ? Icons.check : Icons.content_copy_rounded, size: 14, semanticLabel: copied ? t('已复制', 'Copied') : t('复制地址', 'Copy address')),
    label: Text(widget.value, style: const TextStyle(fontFeatures: _digits)),
  );
}

/// The network's passphrase from the keychain, or from the user for a network made elsewhere.
Future<String?> unlock(BuildContext context, Service service, {bool ask = false}) async {
  final known = ask ? null : await service.secret();
  if (known != null || !context.mounted) return known;
  return showSheet<String>(context, t('输入网络口令', 'Network passphrase'), (_) => const NameForm(secret: true));
}

class InviteForm extends StatefulWidget {
  const InviteForm({super.key, required this.service});
  final Service service;

  @override
  State<InviteForm> createState() => _InviteFormState();
}

class _InviteFormState extends State<InviteForm> {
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
    _command?.stop(); // closing the sheet withdraws the invitation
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

  @override
  Widget build(BuildContext context) {
    if (_added) {
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text(t('新设备已经加入。', 'The new device has joined.')),
          const SizedBox(height: 18),
          FilledButton(onPressed: () => Navigator.pop(context), child: Text(t('完成', 'Done'))),
        ],
      );
    }
    if (_failed != null) {
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          _failed!.text.contains('expired') ? Text(t('邀请码已过期。', 'The invitation has expired.')) : Details(_failed!.text),
          const SizedBox(height: 18),
          FilledButton(onPressed: _start, child: Text(t('重新生成', 'Make a new one'))),
        ],
      );
    }
    if (_code == null) {
      return Row(
        children: [
          const SizedBox.square(dimension: 16, child: CircularProgressIndicator(strokeWidth: 2)),
          const SizedBox(width: 12),
          Text(t('正在准备邀请码…', 'Preparing an invitation…')),
        ],
      );
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Text(
          t(
            '1. 在新设备上打开 Xtrim，选“加入网络”。\n2. 把邀请码发过去，粘贴进去。',
            '1. Open Xtrim on the new device and choose to join a network.\n2. Send it this invitation and paste it there.',
          ),
          style: const TextStyle(height: 1.6),
        ),
        const SizedBox(height: 14),
        Text(
          _code!,
          maxLines: 2,
          overflow: TextOverflow.ellipsis,
          style: TextStyle(fontFamily: 'Menlo', fontSize: 11, color: context.muted),
        ),
        const SizedBox(height: 16),
        CopyButton(_code!, label: t('复制邀请码', 'Copy invitation')),
        const SizedBox(height: 14),
        Text(
          t('只能用一次，10 分钟内有效。请只发给自己的设备，并保持这个窗口打开。', 'It works once, for 10 minutes. Send it only to your own device and keep this window open.'),
          style: TextStyle(fontSize: 13, color: context.muted),
        ),
      ],
    );
  }
}
