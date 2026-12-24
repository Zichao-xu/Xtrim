import 'dart:async';

import 'package:axis/look.dart';
import 'package:axis/stage.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_localizations/flutter_localizations.dart';

import 'service.dart';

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
final inviteCode = RegExp(r'^[0-9a-f]{200,}$');


class XtrimApp extends StatelessWidget {
  const XtrimApp({super.key, required this.service});
  final Service service;

  @override
  Widget build(BuildContext context) => ValueListenableBuilder(
    valueListenable: plainLook,
    builder: (context, plain, _) => MaterialApp(
    title: 'Xtrim',
    debugShowCheckedModeBanner: false,
    theme: appearance(Brightness.light, plain: plain),
    darkTheme: appearance(Brightness.dark, plain: plain),
    localizationsDelegates: GlobalMaterialLocalizations.delegates,
    supportedLocales: const [Locale('en'), Locale('zh')],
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
        scale: .72,
        child: MergeSemantics(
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
      ),
      const SizedBox(width: 4),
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
      IconButton(
        tooltip: t('设置', 'Settings'),
        icon: Icon(Icons.settings_outlined, size: 18, color: context.muted),
        onPressed: () => showSheet<void>(
          context,
          t('设置', 'Settings'),
          (sheet) => Group(
            children: [
              ListTile(
                title: Text(t('本机名称', 'Device name')),
                subtitle: Text(nameOf(service, s.self!)),
                trailing: const Icon(Icons.edit_outlined, size: 18),
                onTap: () {
                  Navigator.pop(sheet);
                  rename(context, service, s.self!);
                },
              ),
              LookSwitch(t('简洁外观', 'Plain look')),
              Fact(t('后台版本', 'Service version'), s.version),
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
      body: LayoutBuilder(
        builder: (context, box) {
          final size = box.biggest, target = service.target;
          final on = joined && s.connected && target == null;
          return Stage(
            on: on,
            busy: joined && !on && (s.running || target != null),
            down: service.rate?.down,
            up: service.rate?.up,
            size: size,
            child: Column(
              children: [
                SizedBox(height: joined ? 52 : 28, child: joined ? _bar(s) : null),
                if (joined) const Divider(height: 1),
                if (ready && service.outdated)
                  Padding(
                    padding: const EdgeInsets.fromLTRB(12, 8, 12, 8),
                    child: Group(
                      children: [
                        ListTile(
                          dense: true,
                          title: Text(t('后台程序需要更新', 'The background programs need an update')),
                          trailing: TextButton(onPressed: () => attempt(context, service.install()), child: Text(t('更新', 'Update'))),
                        ),
                      ],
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
        },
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
  if (others.isNotEmpty && !others.any((d) => d.online)) return t('等待其他设备', 'Waiting for devices');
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
        children: [SelectableText(text.trim().isEmpty ? '-' : text.trim(), style: const TextStyle(fontFamily: 'Menlo', fontSize: 11))],
      ),
    ],
  );
}

/// A button that shows progress and cannot be pressed twice.
class Action extends StatefulWidget {
  const Action({super.key, required this.label, required this.run, this.quiet = false});
  final String label;
  final Future<void> Function()? run;
  final bool quiet;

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
    final child = _busy ? const SizedBox.square(dimension: 16, child: CircularProgressIndicator(strokeWidth: 2)) : Text(widget.label);
    return widget.quiet ? OutlinedButton(onPressed: press, child: child) : FilledButton(onPressed: press, child: child);
  }
}

class InstallPage extends StatelessWidget {
  const InstallPage({super.key, required this.service});
  final Service service;

  @override
  Widget build(BuildContext context) => Moment(
    title: t('连接你的设备', 'Connect your devices'),
    text: t('安装后台服务，让这台 Mac 保持连接。\n安装时，Mac 会请你输入登录密码。', 'Install the background service to stay connected.\nYour Mac will ask for your login password.'),
    children: [Action(label: t('安装', 'Install'), run: () => attempt(context, service.install()))],
  );
}

class StartPage extends StatelessWidget {
  const StartPage({super.key, required this.service});
  final Service service;

  @override
  Widget build(BuildContext context) => Moment(
    title: t('这是第一台设备吗？', 'Is this your first device?'),
    text: t('第一台设备负责邀请其他设备。之后的设备加入它就行。', 'The first device invites the others. Every later device just joins.'),
    children: [
      Action(label: t('是，从这台开始', 'Yes, start here'), run: () => attempt(context, service.create())),
      const SizedBox(height: 12),
      Action(
        quiet: true,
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

/// Tailscale's structure: a bar with the switch, then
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
    if (!s.connected || service.target != null) return _off(s);
    final devices = _exits ? s.devices.where((d) => d.canExit && !d.self).toList() : s.devices;
    final device =
        devices.where((d) => d.id == _selected).firstOrNull ?? (_exits ? devices.where((d) => isExit(s, d)).firstOrNull : null) ?? devices.firstOrNull;
    return Row(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SizedBox(width: 190, child: _places(s)),
        const VerticalDivider(width: 1),
        SizedBox(width: 270, child: _list(s, devices, device)),
        const VerticalDivider(width: 1),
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

  Widget _off(Status s) {
    final idle = !s.running && service.target == null;
    return Moment(
      moving: !idle,
      title: stateText(s, service.target),
      text: t('连接后就能访问你的其他设备。', 'Connect to reach your other devices.'),
      children: [
        // The space stays while it works, so nothing jumps.
        SizedBox(
          height: 48,
          child: idle ? Action(label: t('连接网络', 'Connect'), run: service.busy ? null : () => attempt(context, service.toggle())) : null,
        ),
      ],
    );
  }

  Widget _places(Status s) {
    final exit = s.devices.where((d) => isExit(s, d)).firstOrNull;
    Widget place(IconData icon, String label, bool exits) => Pick(
      selected: _exits == exits,
      onTap: () => _go(exits, exits ? exit?.id : null),
      child: Row(
        children: [
          Icon(icon, size: 18, color: context.muted),
          const SizedBox(width: 10),
          Expanded(child: Text(label)),
        ],
      ),
    );
    return Padding(
      padding: const EdgeInsets.all(10),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Group(
            inverse: true,
            children: [
              InkWell(
                onTap: () => _go(true, exit?.id),
                child: Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 9),
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(
                        s.exit.isEmpty
                            ? t('不使用', 'None')
                            : exit == null
                            ? t('已失效', 'Unavailable')
                            : nameOf(service, exit),
                        maxLines: 1,
                        overflow: TextOverflow.ellipsis,
                        style: const TextStyle(fontWeight: FontWeight.w600),
                      ),
                      const SizedBox(height: 1),
                      Builder(
                        builder: (context) => Text(t('当前出口', 'Exit in use'), style: TextStyle(fontSize: 12, color: context.muted)),
                      ),
                    ],
                  ),
                ),
              ),
            ],
          ),
          const SizedBox(height: 10),
          place(Icons.devices_outlined, t('设备', 'Devices'), false),
          const SizedBox(height: 2),
          place(Icons.logout_rounded, t('出口节点', 'Exits'), true),
          const Spacer(),
          if (s.admin)
            Pick(
              selected: false,
              onTap: _add,
              child: Row(
                children: [
                  Icon(Icons.add_rounded, size: 18, color: context.muted),
                  const SizedBox(width: 10),
                  Expanded(child: Text(t('添加设备', 'Add device'))),
                ],
              ),
            )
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
          padding: const EdgeInsets.fromLTRB(20, 16, 20, 12),
          child: Row(
            children: [
              Expanded(
                child: Text(_exits ? t('出口节点', 'Exits') : t('网络设备', 'Devices'), style: const TextStyle(fontSize: 18, fontWeight: FontWeight.w600)),
              ),
              if (!_exits && s.devices.length > 1) Text(t('$online / ${s.devices.length - 1} 在线', '$online / ${s.devices.length - 1} online'), style: faint),
            ],
          ),
        ),
        Padding(
          padding: const EdgeInsets.fromLTRB(10, 0, 10, 8),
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
              border: OutlineInputBorder(borderRadius: BorderRadius.circular(2), borderSide: BorderSide.none),
              prefixIcon: Icon(Icons.search, size: 18, color: context.muted),
              prefixIconConstraints: const BoxConstraints(minWidth: 36, minHeight: 36),
              hintText: t('搜索', 'Search'),
            ),
          ),
        ),
        Expanded(
          child: ListView(
            padding: const EdgeInsets.fromLTRB(10, 0, 10, 10),
            children: [
              if (_exits)
                Pick(
                  selected: false,
                  onTap: service.busy || s.exit.isEmpty ? null : () => _exit(s, null),
                  child: Row(
                    children: [
                      Expanded(child: Text(t('不使用出口', 'No exit'))),
                      if (s.exit.isEmpty) Icon(Icons.check, size: 18, color: context.live),
                    ],
                  ),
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
      padding: const EdgeInsets.only(bottom: 2),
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
            Mark(on),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(
                    nameOf(service, d),
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                    style: TextStyle(fontSize: 14, fontWeight: FontWeight.w500, color: on ? context.ink : context.muted),
                  ),
                  const SizedBox(height: 2),
                  Text(d.ip, style: context.look.figures.copyWith(fontSize: 12, color: context.muted)),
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
  final VoidCallback? onTap;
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
      color: widget.selected ? context.ink.withValues(alpha: .1) : Colors.transparent,
      shape: context.look.control,
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: widget.onTap,
        onSecondaryTapUp: widget.onMenu == null ? null : (e) => widget.onMenu!(e.globalPosition),
        child: ConstrainedBox(
          constraints: const BoxConstraints(minHeight: 36),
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

/// The chosen device. Rates belong to this Mac, totals to the others.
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

  @override
  Widget build(BuildContext context) {
    final s = service.status!;
    final ms = device.milliseconds;
    final used = isExit(s, device);
    final small = TextStyle(fontSize: 12, color: context.muted, height: 1.5);
    return ListView(
      padding: const EdgeInsets.fromLTRB(20, 10, 20, 20),
      children: [
        Row(
          children: [
            Expanded(
              child: Text(
                nameOf(service, device),
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: const TextStyle(fontSize: 18, fontWeight: FontWeight.w600),
              ),
            ),
            IconButton(
              tooltip: t('改名', 'Rename'),
              icon: Icon(Icons.edit_outlined, size: 16, color: context.muted),
              onPressed: () => rename(context, service, device),
            ),
          ],
        ),
        Row(
          children: [
            Mark(device.self || device.online),
            const SizedBox(width: 8),
            Text(device.self ? stateText(s) : deviceState(s, device), style: TextStyle(fontSize: 13, color: context.muted)),
          ],
        ),
        const SizedBox(height: 20),
        Group(children: [CopyLine(label: t('网络地址', 'Address'), value: device.ip)]),
        const SizedBox(height: 12),
        if (device.self)
          Traffic(labels: (t('接收', 'In'), t('发送', 'Out')), down: service.rate?.down, up: service.rate?.up)
        else
          Group(
            children: [
              Fact(t('往返延迟', 'Round trip'), device.online && ms != null ? t('${ms.round()} 毫秒', '${ms.round()} ms') : t('暂无', 'None yet')),
              if (device.peer != null) ...[
                Fact(t('已接收', 'Received'), _size(device.received)),
                Fact(t('已发送', 'Sent'), _size(device.sent)),
              ],
            ],
          ),
        if (device.canExit && !device.self) ...[
          const SizedBox(height: 20),
          Action(
            quiet: true,
            label: used ? t('停用出口', 'Stop using this exit') : t('设为出口节点', 'Use as exit'),
            run: !service.busy && (used || device.online) ? exit : null,
          ),
          const SizedBox(height: 8),
          Text(
            used ? t('这台 Mac 正通过该设备上网。', 'This Mac reaches the internet through it.') : t('这台 Mac 将通过该设备上网。', 'This Mac will reach the internet through it.'),
            style: small,
          ),
        ],
        if (s.admin && !device.self) ...[
          const SizedBox(height: 20),
          Align(
            alignment: Alignment.centerLeft,
            child: TextButton(
              style: TextButton.styleFrom(padding: EdgeInsets.zero, foregroundColor: Theme.of(context).colorScheme.error),
              onPressed: service.busy ? null : () => remove(context, service, device),
              child: Text(t('移除设备', 'Remove device')),
            ),
          ),
        ],
      ],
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
  const CopyLine({super.key, required this.label, required this.value});
  final String label, value;

  @override
  State<CopyLine> createState() => _CopyLineState();
}

class _CopyLineState extends State<CopyLine> with _Copies {
  @override
  Widget build(BuildContext context) => InkWell(
    onTap: () => copy(widget.value),
    child: Padding(
      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 10),
      child: Row(
        children: [
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(widget.value, style: context.look.figures.copyWith(fontSize: 13)),
                const SizedBox(height: 1),
                Text(copied ? t('已复制', 'Copied') : widget.label, style: TextStyle(fontSize: 12, color: context.muted)),
              ],
            ),
          ),
          Icon(copied ? Icons.check : Icons.content_copy_rounded, size: 15, color: copied ? context.ink : context.muted),
        ],
      ),
    ),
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
