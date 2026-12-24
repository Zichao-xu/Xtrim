import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_localizations/flutter_localizations.dart';

import 'controls.dart';

void main(List<String> args) => runApp(XtrimApp(tv: args.contains('tv')));

const cut = BeveledRectangleBorder(
  borderRadius: BorderRadius.only(
    topRight: Radius.circular(8),
    bottomLeft: Radius.circular(8),
  ),
);

ThemeData appearance(Brightness brightness) {
  final dark = brightness == Brightness.dark;
  final ink = dark ? Colors.white : const Color(0xff141414);
  final surface = dark ? const Color(0xff1e1f21) : Colors.white;
  return ThemeData(
    elevatedButtonTheme: ElevatedButtonThemeData(
      style: ElevatedButton.styleFrom(
        side: BorderSide(color: Colors.white.withValues(alpha: .28)),
      ),
    ),
    outlinedButtonTheme: OutlinedButtonThemeData(
      style: OutlinedButton.styleFrom(
        side: BorderSide(color: ink.withValues(alpha: .24)),
      ),
    ),
    brightness: brightness,
    scaffoldBackgroundColor: dark
        ? const Color(0xff0e0f10)
        : const Color(0xffededee),
    colorScheme: ColorScheme.fromSeed(
      seedColor: ink,
      brightness: brightness,
      primary: ink,
      onPrimary: surface,
      surface: surface,
      onSurface: ink,
      onSurfaceVariant: ink.withValues(alpha: .7),
      surfaceTint: Colors.transparent,
    ),
    dividerColor: ink.withValues(alpha: .12),
    bottomSheetTheme: BottomSheetThemeData(
      backgroundColor: surface,
      shape: const BeveledRectangleBorder(
        borderRadius: BorderRadius.only(topRight: Radius.circular(22)),
      ),
    ),
    filledButtonTheme: FilledButtonThemeData(
      style: FilledButton.styleFrom(shape: cut, minimumSize: const Size(0, 48)),
    ),
    textButtonTheme: TextButtonThemeData(
      style: TextButton.styleFrom(shape: cut),
    ),
  );
}

class XtrimApp extends StatelessWidget {
  const XtrimApp({super.key, this.tv = false});
  final bool tv;
  @override
  Widget build(BuildContext context) => MaterialApp(
    title: 'Xtrim',
    debugShowCheckedModeBanner: false,
    locale: const Locale('zh', 'CN'),
    supportedLocales: const [Locale('zh', 'CN')],
    localizationsDelegates: GlobalMaterialLocalizations.delegates,
    theme: appearance(Brightness.light),
    darkTheme: appearance(Brightness.dark),
    builder: (_, child) => NavigationControls(tv: tv, child: child!),
    home: Dashboard(tv: tv),
  );
}

typedef Device = ({
  String name,
  String ip,
  bool active,
  int? latency,
  String? exitId,
});

class Dashboard extends StatefulWidget {
  const Dashboard({super.key, this.tv = false});
  final bool tv;
  @override
  State<Dashboard> createState() => _DashboardState();
}

// A geometric search from the low connection button skips the first rows
// in a long list. Cross columns at predictable anchors, then scroll normally.
class _PaneTraversal extends ReadingOrderTraversalPolicy {
  final action = FocusNode();
  final peers = FocusNode(skipTraversal: true);

  @override
  bool inDirection(FocusNode currentNode, TraversalDirection direction) {
    if (direction == TraversalDirection.right && !peers.hasFocus) {
      final first = peers.traversalDescendants.firstOrNull;
      if (first != null) {
        requestFocusCallback(first);
        return true;
      }
    }
    if (direction == TraversalDirection.left &&
        peers.hasFocus &&
        action.canRequestFocus) {
      requestFocusCallback(action);
      return true;
    }
    return super.inDirection(currentNode, direction);
  }
}

class _DashboardState extends State<Dashboard> {
  final panes = _PaneTraversal();
  // Reparent the same controls on rotation so the focused button keeps its ink state.
  final stageKey = GlobalKey();
  static const channel = MethodChannel('xtrim/mesh');
  static const network = '我的网络';
  Timer? timer;
  bool polling = false, busy = false, joined = false;
  String state = 'off', address = '', message = '';
  bool automatic = false, purity = false, strict = false;
  bool guardInactive = false;
  bool get managed => automatic || purity;
  String get manualHint => purity ? '切换出口前请先退出纯良模式。' : '切换出口前请先关闭自动守护。';
  List<String> trusted = [];
  List<Device> devices = [];
  String selected = '', core = '';
  String? inspected;
  bool get connected => state == 'up' && !missingReport;
  static const exitWarning =
      '普通出口可查看和转发 IPv4 流量及系统 DNS。IPv6 仍走本地。切换时 VPN 会短暂断开。';
  ({String id, bool purity})? pendingExit;
  Device? get gateway => devices.where((d) => d.exitId == selected).firstOrNull;
  double? sampleTime;
  int rx = 0, tx = 0;
  String? down, up;

  bool get running => state == 'up' || state == 'starting';
  bool get missingReport => state == 'up' && address.isEmpty;
  bool get online => state == 'up' && devices.any((d) => d.active);
  String get label => purity && !strict
      ? '请检查设置'
      : switch (state) {
          'up' =>
            missingReport
                ? 'VPN 已启动'
                : selected.isNotEmpty && gateway?.active != true
                ? '等待出口'
                : online
                ? '已连接'
                : '等待对端',
          'starting' => '连接中',
          'stopping' => '断开中',
          _ => '未连接',
        };
  String get hint {
    if (guardInactive) return '自动守护未运行。请打开设置并重新保存，或关闭自动守护。';
    if (purity && !strict) return '纯良设置未生效。请退出纯良模式，再从出口节点重新开启。';
    if (message.isNotEmpty) return message;
    if (purity) {
      if (state != 'up') return '纯良尚未连接，当前无法确认防泄漏保护。';
      if (missingReport) return '等待纯良隧道确认，暂时无法核实出口状态。';
      if (gateway == null) return '出口授权已失效。纯良保留全局路由，暂停上网。';
      if (!gateway!.active) return '纯良正在等待出口恢复，国内外访问均可能中断。';
      return '纯良模式 · 国内外 IPv4 和系统 DNS 经 ${gateway!.name}。IPv6 不转发。';
    }
    if (state == 'starting') return '正在验证网络身份并启动 VPN。';
    if (missingReport) return '暂未收到 VPN 扩展的设备信息，正在重试。';
    if (state == 'up' && selected.isNotEmpty) {
      final peer = gateway;
      if (peer == null) return '出口授权已失效，已暂停外网 IPv4 转发。';
      if (!peer.active) return '等待出口节点上线，外网 IPv4 暂不可用。';
      return 'IPv4 和系统 DNS 经 ${peer.name}（${peer.ip}），IPv6 仍走本地。';
    }
    if (state == 'up' && !online) return 'VPN 已启动，等待收到设备的认证数据。';
    if (online) return '仅网络成员地址通过 Xtrim。';
    if (automatic) return '受信任的 Wi-Fi 下断开 VPN，其他网络自动连接。';
    return joined ? '已保留网络身份，可以重新连接。' : '请使用网络管理员提供的一次性邀请加入。';
  }

  String route(Device d) => d.exitId == selected
      ? '出口节点'
      : !d.active
      ? '未确认'
      : d.latency == null
      ? '已连接'
      : '直连';

  @override
  void initState() {
    super.initState();
    refresh();
    timer = Timer.periodic(const Duration(seconds: 1), (_) => refresh());
  }

  @override
  void dispose() {
    timer?.cancel();
    panes.action.dispose();
    panes.peers.dispose();
    super.dispose();
  }

  String failure(Object e) => switch (e is PlatformException ? e.code : '') {
    'androidPermission' => '未获 VPN 授权，请在系统提示中允许连接。',
    'wifiPermission' => '识别受信任 Wi-Fi 需要精确位置权限。也可清空名单，让所有网络都连接 VPN。',
    'wifiLocation' => '请打开系统定位服务后再保存，或清空受信任名单。',
    'androidStart' => 'VPN 未能启动，请检查系统的 VPN 设置。',
    'guard' => '守护设置未保存，请检查系统 VPN 配置后重试。',
    'purity' => '请在设置中检查纯良状态，退出纯良模式后才能手动操作。',
    'automatic' => '请先关闭自动守护再手动操作。',
    'permission' => '无法配置 VPN，请检查签名权限并允许添加 VPN。',
    'extension' => '未找到 VPN 扩展，请检查安装包和扩展签名。',
    'busy' => 'VPN 正在切换，请稍后重试。',
    'start' => 'VPN 未能启动，请检查系统授权和扩展签名。',
    _ => '暂时无法读取 VPN 状态。',
  };

  int generation = 0;
  Future<void> refresh() async {
    if (busy || polling) return;
    polling = true;
    final request = generation;
    try {
      final s = await channel
          .invokeMapMethod<String, dynamic>('status')
          .timeout(const Duration(seconds: 3));
      if (!mounted || busy || request != generation || s == null) return;
      setState(() {
        final next = s['state'] as String;
        automatic = s['guard'] == true;
        guardInactive = s['guardInactive'] == true;
        purity = s['purity'] == true;
        strict = s['strict'] == true;
        trusted = List<String>.from(s['trusted'] ?? []);
        if (next == 'off' && running && !managed) {
          message = joined
              ? '连接已中断，请检查网络和成员资格。'
              : '未能加入，请检查邀请是否有效、邀请方是否在线及 VPN 权限。';
        } else if (s['reconnect'] == true) {
          message = '请断开再连接一次，启用新版状态同步。无需重新加入。';
        } else if (next == 'up' || message == '暂时无法读取 VPN 状态。') {
          message = '';
        }
        state = next;
        selected = s['selected'] as String? ?? '';
        core = s['core'] as String? ?? '';
        joined = next == 'up' || s['saved'] == true;
        address = s['ip'] as String? ?? '';
        devices = [
          for (final p in (s['peers'] as List? ?? []))
            (
              name: memberName(p['name']),
              ip: p['ip'] as String,
              active: p['active'] == true,
              exitId: p['exitId'] as String?,
              latency: p['rtt'] as int?,
            ),
        ];
        if (!connected || !devices.any((d) => d.ip == inspected)) {
          inspected = null;
        }
        final t = (s['time'] as num?)?.toDouble();
        final received = s['rx'] as int? ?? 0;
        final sent = s['tx'] as int? ?? 0;
        if (t == null ||
            sampleTime == null ||
            t < sampleTime! ||
            received < rx ||
            sent < tx) {
          down = up = null;
        } else if (t > sampleTime!) {
          final elapsed = t - sampleTime!;
          down = ((received - rx) / elapsed / 1000).toStringAsFixed(1);
          up = ((sent - tx) / elapsed / 1000).toStringAsFixed(1);
        }
        sampleTime = t;
        rx = received;
        tx = sent;
      });
    } catch (e) {
      if (mounted && request == generation) {
        setState(() {
          pendingExit = null;
          message = failure(e);
          address = '';
          sampleTime = null;
          devices = [];
          down = up = null;
        });
      }
    } finally {
      polling = false;
      if (managed) pendingExit = null;
      if (mounted && state == 'off' && pendingExit != null) await toggle();
    }
  }

  String memberName(String name) {
    final generated = RegExp(r'^member-([0-9a-f]+)$').firstMatch(name);
    if (generated != null) return '网络设备';
    return name.isEmpty ? '网络设备' : name;
  }

  Future<void> toggle() async {
    if (busy || state == 'stopping' || managed) return;
    String? invitation;
    final stop = running;
    if (!stop && !joined) {
      invitation = await invite();
      if (!mounted || invitation == null || running) return;
    }
    generation++;
    setState(() {
      busy = true;
      message = '';
    });
    try {
      final choice = pendingExit;
      if (!stop) pendingExit = null;
      await channel.invokeMethod<void>(
        stop ? 'stop' : 'start',
        stop || choice == null
            ? invitation
            : {'selected': choice.id, if (choice.purity) 'purity': true},
      );
      if (mounted) {
        setState(() {
          state = stop ? 'stopping' : 'starting';
          address = '';
          sampleTime = null;
          devices = [];
          down = up = null;
        });
      }
    } catch (e) {
      if (mounted) {
        setState(() {
          pendingExit = null;
          message = failure(e);
        });
      }
    } finally {
      if (mounted) {
        setState(() {
          busy = false;
        });
      }
    }
  }

  Future<String?> invite() async {
    String input = '';
    String? error;
    return sheet<String>('加入网络', [
      Text(
        widget.tv
            ? '可用手机遥控器的键盘粘贴一次性邀请。首次连接时，请允许 Xtrim 添加 VPN 配置。'
            : '粘贴管理员生成的私密邀请。首次连接时，请允许 Xtrim 添加 VPN 配置。',
      ),
      const SizedBox(height: 16),
      StatefulBuilder(
        builder: (context, update) => Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            TextField(
              textInputAction: TextInputAction.next,
              obscureText: true,
              autocorrect: false,
              enableSuggestions: false,
              enableIMEPersonalizedLearning: false,
              onChanged: (s) => input = s.trim(),
              decoration: InputDecoration(
                labelText: '一次性邀请',
                errorText: error,
                border: const OutlineInputBorder(),
              ),
            ),
            const SizedBox(height: 16),
            FilledButton(
              onPressed: () {
                if (!RegExp(r'^4158493[6789][a-f0-9]+$').hasMatch(input) ||
                    input.length.isOdd) {
                  update(() => error = '请输入完整的 Xtrim 网络邀请');
                  return;
                }
                Navigator.pop(context, input);
              },
              child: const Text('加入并连接'),
            ),
          ],
        ),
      ),
    ]);
  }

  Future<void> openSettings() => sheet<void>('设置', [
    panel(
      Column(
        children: [
          ListTile(
            leading: const Icon(Icons.shield_outlined),
            title: Text(purity ? '纯良模式' : '自动守护'),
            subtitle: Text(
              guardInactive
                  ? '需要检查'
                  : managed
                  ? '已开启'
                  : '未开启',
            ),
            trailing: const Icon(Icons.chevron_right),
            onTap: () => protection(fromSettings: true),
          ),
          if (joined) ...[
            Divider(height: 1, color: Theme.of(context).dividerColor),
            ListTile(
              leading: const Icon(Icons.hub_outlined),
              title: const Text('网络信息'),
              trailing: const Icon(Icons.chevron_right),
              onTap: choose,
            ),
          ],
        ],
      ),
    ),
    if (core.isNotEmpty)
      Padding(
        padding: const EdgeInsets.only(top: 20),
        child: Text(
          'AXIS 核心 ${core.replaceFirst('-dirty', '（本地构建）')}',
          style: TextStyle(color: muted),
        ),
      ),
  ]);

  Future<void> protection({bool fromSettings = false}) async {
    if (purity) {
      final leave = await sheet<bool>('纯良模式', [
        Text(hint),
        const Text('所有 Wi-Fi 和蜂窝网络都请求连接。受信任名单已暂停。系统必要流量可能例外。手动关闭 VPN 后无法保护。'),
        const Text('退出后将断开 VPN 并恢复手动控制，网络可以直连。'),
        const SizedBox(height: 16),
        FilledButton(
          onPressed: () => Navigator.pop(context, true),
          child: const Text('退出纯良并断开'),
        ),
      ]);
      if (leave != true || !mounted || busy) return;
      if (fromSettings) Navigator.pop(context);
      generation++;
      setState(() => busy = true);
      try {
        await channel.invokeMethod<void>('endPurity');
        if (mounted) {
          setState(() {
            state = 'stopping';
            address = '';
            devices = [];
            message = '';
          });
        }
      } catch (e) {
        if (mounted) {
          ScaffoldMessenger.of(
            context,
          ).showSnackBar(SnackBar(content: Text(failure(e))));
        }
      } finally {
        if (mounted) {
          setState(() => busy = false);
          await refresh();
        }
      }
      return;
    }
    var enabled = automatic;
    final names = [...trusted];
    var input = '';
    String? error;
    final saved = await Navigator.of(context).push<bool>(
      MaterialPageRoute(
        builder: (context) => Scaffold(
          appBar: AppBar(
            title: const Text('守护设置'),
            centerTitle: true,
            leading: joined
                ? null
                : IconButton(
                    autofocus: true,
                    tooltip: '返回',
                    icon: const BackButtonIcon(),
                    onPressed: () => Navigator.maybePop(context),
                  ),
          ),
          body: SafeArea(
            child: Align(
              alignment: Alignment.topCenter,
              child: ConstrainedBox(
                constraints: const BoxConstraints(maxWidth: 600),
                child: SingleChildScrollView(
                  padding: const EdgeInsets.fromLTRB(18, 16, 18, 28),
                  child: StatefulBuilder(
                    builder: (context, update) {
                      void save() async {
                        final next = [...names];
                        if (input.isNotEmpty) {
                          if (input.trim().isEmpty ||
                              utf8.encode(input).length > 32) {
                            update(() => error = '名称不能为空，最多 32 字节');
                            return;
                          }
                          if (next.contains(input)) {
                            update(() => error = '已添加这个 Wi-Fi');
                            return;
                          }
                          next.add(input);
                        }
                        if (busy || !mounted) return;
                        generation++;
                        setState(() => busy = true);
                        update(() => error = null);
                        try {
                          await channel.invokeMethod<void>('guard', {
                            'enabled': enabled,
                            'trusted': next,
                          });
                          if (!mounted) return;
                          setState(() {
                            automatic = enabled;
                            trusted = next;
                            message = '';
                          });
                          if (context.mounted &&
                              ModalRoute.of(context)!.isCurrent) {
                            Navigator.pop(context, true);
                          }
                        } catch (e) {
                          if (context.mounted) update(() => error = failure(e));
                        } finally {
                          if (mounted) {
                            setState(() => busy = false);
                            if (context.mounted) update(() {});
                          }
                        }
                      }

                      return Column(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          panel(
                            Padding(
                              padding: const EdgeInsets.fromLTRB(16, 4, 16, 16),
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                children: [
                                  SwitchListTile(
                                    autofocus: joined,
                                    contentPadding: EdgeInsets.zero,
                                    secondary: const Icon(
                                      Icons.shield_outlined,
                                    ),
                                    title: const Text(
                                      '自动守护',
                                      style: TextStyle(
                                        fontWeight: FontWeight.bold,
                                      ),
                                    ),
                                    value: enabled,
                                    onChanged: busy || !joined
                                        ? null
                                        : (v) => update(() => enabled = v),
                                  ),
                                  const Text('受信任的 Wi-Fi 下断开 VPN，其他网络自动连接。'),
                                  if (!joined)
                                    const Padding(
                                      padding: EdgeInsets.only(top: 10),
                                      child: Text('请先在首页加入网络，再开启自动守护。'),
                                    ),
                                ],
                              ),
                            ),
                          ),
                          if (joined) ...[
                            const SizedBox(height: 16),
                            const Text('纯良模式需在设备列表中点选在线出口开启。请先关闭自动守护。'),
                            const SizedBox(height: 24),
                            panel(
                              Padding(
                                padding: const EdgeInsets.all(16),
                                child: Column(
                                  crossAxisAlignment:
                                      CrossAxisAlignment.stretch,
                                  children: [
                                    Text(
                                      '受信任的 Wi-Fi',
                                      style: Theme.of(context)
                                          .textTheme
                                          .titleMedium
                                          ?.copyWith(
                                            fontWeight: FontWeight.bold,
                                          ),
                                    ),
                                    const SizedBox(height: 8),
                                    const Text('同名 Wi-Fi 也会被信任，请避免添加常见名称。'),
                                    if (Theme.of(context).platform ==
                                        TargetPlatform.android)
                                      const Text(
                                        'Android 需要精确位置权限才能识别 Wi-Fi 名称。无法识别时仍连接 VPN。',
                                      ),
                                    for (final name in names)
                                      ListTile(
                                        contentPadding: EdgeInsets.zero,
                                        title: Text(name),
                                        trailing: IconButton(
                                          tooltip: '移除',
                                          icon: const Icon(
                                            Icons.remove_circle_outline,
                                          ),
                                          onPressed: busy
                                              ? null
                                              : () => update(
                                                  () => names.remove(name),
                                                ),
                                        ),
                                      ),
                                    const SizedBox(height: 12),
                                    TextField(
                                      enabled: !busy,
                                      textInputAction: TextInputAction.next,
                                      autocorrect: false,
                                      enableSuggestions: false,
                                      smartQuotesType: SmartQuotesType.disabled,
                                      smartDashesType: SmartDashesType.disabled,
                                      decoration: const InputDecoration(
                                        labelText: '添加 Wi-Fi 名称',
                                        border: OutlineInputBorder(),
                                      ),
                                      onChanged: (v) => update(() {
                                        input = v;
                                        error = null;
                                      }),
                                    ),
                                    if (enabled &&
                                        names.isEmpty &&
                                        input.isEmpty)
                                      const Text('列表为空，所有网络都会自动连接 VPN。'),
                                  ],
                                ),
                              ),
                            ),
                            if (error != null)
                              Text(
                                error!,
                                style: TextStyle(
                                  color: Theme.of(context).colorScheme.error,
                                ),
                              ),
                            const SizedBox(height: 16),
                            FilledButton(
                              onPressed: busy ? null : save,
                              child: Text(busy ? '保存中…' : '保存'),
                            ),
                          ],
                        ],
                      );
                    },
                  ),
                ),
              ),
            ),
          ),
        ),
      ),
    );
    if (saved == true && mounted) {
      if (fromSettings) Navigator.pop(context);
      await refresh();
    }
  }

  Future<void> choose() => sheet<void>(network, [
    Text(hint),
    if (address.isNotEmpty)
      ListTile(
        contentPadding: EdgeInsets.zero,
        title: const Text('本机地址'),
        subtitle: Text(address),
        trailing: const Icon(Icons.copy_rounded),
        onTap: () => copy(address),
      ),
  ]);

  String get exitName => selected.isEmpty ? '不使用出口' : gateway?.name ?? '出口已失效';

  Future<void> chooseExit() async {
    final options = devices.where((d) => d.exitId != null);
    final choice = await sheet<String>('选择出口节点', [
      Text(managed ? manualHint : exitWarning),
      const SizedBox(height: 16),
      panel(
        Column(
          children: [
            ListTile(
              title: const Text('不使用出口'),
              trailing: selected.isEmpty ? const Icon(Icons.check) : null,
              enabled: !managed && !busy,
              onTap: () => Navigator.pop(context, ''),
            ),
            for (final d in options) ...[
              Divider(height: 1, color: Theme.of(context).dividerColor),
              ListTile(
                title: Text(d.name),
                subtitle: Text(d.active ? d.ip : '${d.ip} · 离线'),
                trailing: selected == d.exitId ? const Icon(Icons.check) : null,
                enabled: d.active && !managed && !busy,
                onTap: () => Navigator.pop(context, d.exitId),
              ),
            ],
          ],
        ),
      ),
      if (options.isEmpty)
        const Padding(
          padding: EdgeInsets.only(top: 16),
          child: Text('网络中还没有可用的出口节点。'),
        ),
    ]);
    if (mounted && choice != null && choice != selected) {
      await switchExit(choice);
    }
  }

  Future<void> switchExit(String id, {bool protect = false}) async {
    if (managed) return;
    if (busy || !connected) return;
    if (id.isNotEmpty && !devices.any((d) => d.exitId == id && d.active)) {
      return;
    }
    pendingExit = (id: id, purity: protect);
    await toggle();
  }

  Future<void> copy(String ip) async {
    await Clipboard.setData(ClipboardData(text: ip));
    if (!mounted) return;
    ScaffoldMessenger.of(context)
      ..hideCurrentSnackBar()
      ..showSnackBar(
        const SnackBar(
          content: Text('已复制地址'),
          behavior: SnackBarBehavior.floating,
        ),
      );
  }

  Future<T?> sheet<T>(String title, List<Widget> children) {
    Widget contents(BuildContext context) => SingleChildScrollView(
      padding: const EdgeInsets.fromLTRB(22, 0, 22, 24),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              Expanded(
                child: Text(
                  title,
                  style: const TextStyle(
                    fontSize: 22,
                    fontWeight: FontWeight.w700,
                  ),
                ),
              ),
              IconButton(
                tooltip: '关闭',
                autofocus: true,
                onPressed: () => Navigator.pop(context),
                icon: const Icon(Icons.close),
              ),
            ],
          ),
          const SizedBox(height: 16),
          ...children,
        ],
      ),
    );
    if (MediaQuery.sizeOf(context).shortestSide >= 600 || widget.tv) {
      return showDialog<T>(
        context: context,
        builder: (context) => Dialog(
          shape: cut,
          backgroundColor: Theme.of(context).colorScheme.surface,
          child: ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 560),
            child: Padding(
              padding: const EdgeInsets.only(top: 16),
              child: contents(context),
            ),
          ),
        ),
      );
    }
    return showModalBottomSheet<T>(
      context: context,
      useSafeArea: true,
      showDragHandle: true,
      isScrollControlled: true,
      builder: (context) => SafeArea(
        child: Padding(
          padding: EdgeInsets.only(
            bottom: MediaQuery.viewInsetsOf(context).bottom,
          ),
          child: contents(context),
        ),
      ),
    );
  }

  Widget exitAction({
    required bool current,
    required VoidCallback? onPressed,
  }) => Padding(
    padding: const EdgeInsets.only(top: 16),
    child: OutlinedButton.icon(
      style: OutlinedButton.styleFrom(
        shape: cut,
        minimumSize: const Size(0, 48),
        foregroundColor: ink,
      ),
      onPressed: onPressed,
      icon: const Icon(Icons.sync_rounded, size: 18),
      label: Text(current ? '停用出口并重新连接' : '设为出口节点并重连'),
    ),
  );

  List<Widget> deviceContent(Device d, void Function(String) finish) {
    final current = d.exitId == selected;
    return [
      for (final row in [
        ('所在网络', network),
        ('连接方式', route(d)),
        ('往返延迟', online && d.latency != null ? '${d.latency} 毫秒' : '暂无'),
        ('网络地址', d.ip),
      ])
        Padding(
          padding: const EdgeInsets.symmetric(vertical: 10),
          child: Wrap(
            alignment: WrapAlignment.spaceBetween,
            spacing: 12,
            children: [
              Text(row.$1, style: TextStyle(color: muted)),
              Text(row.$2),
            ],
          ),
        ),
      if (d.exitId != null) ...[
        const SizedBox(height: 12),
        if (managed)
          Text(manualHint)
        else ...[
          const Text(exitWarning),
          exitAction(
            current: current,
            onPressed: current || d.active
                ? () => finish(current ? 'clear' : 'exit')
                : null,
          ),
          if (d.active) ...[
            const SizedBox(height: 16),
            const Text(
              '纯良模式会在所有网络上自动连接此出口，国内也走出口。出口掉线可能断网，局域网、推送和 IPv6 可能不可用。重连期间保护有空窗。',
            ),
            const SizedBox(height: 8),
            OutlinedButton.icon(
              style: OutlinedButton.styleFrom(
                shape: cut,
                minimumSize: const Size(0, 48),
              ),
              onPressed: () => finish('purity'),
              icon: const Icon(Icons.shield_outlined),
              label: const Text('开启纯良并重连'),
            ),
          ],
        ],
      ],
      const SizedBox(height: 18),
      FilledButton.icon(
        onPressed: () => finish('copy'),
        icon: const Icon(Icons.copy_rounded, size: 18),
        label: const Text('复制地址'),
      ),
    ];
  }

  Future<void> details(Device d, {required bool split}) async {
    if (split) {
      setState(() => inspected = d.ip);
      return;
    }
    final navigator = Navigator.of(context);
    final action = widget.tv
        ? await sheet<String>(d.name, deviceContent(d, (a) => navigator.pop(a)))
        : await navigator.push<String>(
            MaterialPageRoute(
              builder: (page) => Scaffold(
                appBar: AppBar(title: Text(d.name)),
                body: SafeArea(
                  child: Align(
                    alignment: Alignment.topCenter,
                    child: ConstrainedBox(
                      constraints: const BoxConstraints(maxWidth: 600),
                      child: SingleChildScrollView(
                        padding: const EdgeInsets.all(22),
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.stretch,
                          children: deviceContent(
                            d,
                            (a) => Navigator.pop(page, a),
                          ),
                        ),
                      ),
                    ),
                  ),
                ),
              ),
            ),
          );
    if (mounted && action != null) await deviceAction(d, action);
  }

  Future<void> deviceAction(Device d, String action) async {
    if (action == 'purity') await switchExit(d.exitId!, protect: true);
    if (action == 'exit' && d.exitId != selected) await switchExit(d.exitId!);
    if (action == 'clear' && d.exitId == selected) await switchExit('');
    if (action == 'copy') await copy(d.ip);
  }

  Color get ink => Theme.of(context).colorScheme.onSurface;
  Color get muted => ink.withValues(alpha: .66);

  Widget panel(Widget child, {double corner = 12}) => Material(
    color: Theme.of(context).colorScheme.surface,
    shape: BeveledRectangleBorder(
      side: BorderSide(color: ink.withValues(alpha: .09)),
      borderRadius: BorderRadius.only(
        topRight: Radius.circular(corner),
        bottomLeft: Radius.circular(corner),
      ),
    ),
    clipBehavior: Clip.antiAlias,
    child: child,
  );

  Widget get brand {
    final dark = Theme.of(context).brightness == Brightness.dark;
    return Row(
      children: [
        Image.asset(
          'assets/brand-${dark ? 'dark' : 'light'}.png',
          width: 44,
          height: 44,
          semanticLabel: 'Xtrim',
        ),
        if (MediaQuery.sizeOf(context).shortestSide >= 600 || widget.tv)
          Padding(
            padding: const EdgeInsets.only(left: 10),
            child: Image.asset(
              'assets/XtrimWordmark.png',
              height: 14,
              color: ink,
              excludeFromSemantics: true,
            ),
          ),
        const Spacer(),
        IconButton(
          tooltip: '设置',
          style: IconButton.styleFrom(
            foregroundColor: ink,
            minimumSize: const Size.square(44),
          ),
          onPressed: busy ? null : openSettings,
          icon: const Icon(Icons.settings_outlined),
        ),
      ],
    );
  }

  Widget readout(String label, String? value, Color ink) => Wrap(
    alignment: WrapAlignment.end,
    spacing: 8,
    children: [
      Text(
        label,
        style: TextStyle(fontSize: 13, color: ink.withValues(alpha: .66)),
      ),
      Text(
        value != null ? '$value KB/s' : '—',
        style: const TextStyle(
          fontSize: 13,
          fontWeight: FontWeight.w600,
          fontFeatures: [FontFeature.tabularFigures()],
        ),
      ),
    ],
  );

  String get actionLabel => purity
      ? '纯良设置'
      : automatic
      ? guardInactive
            ? '检查守护设置'
            : '自动守护中'
      : running
      ? '断开连接'
      : joined
      ? '连接网络'
      : '加入网络';

  Widget get connection {
    final VoidCallback? press = busy || state == 'stopping'
        ? null
        : managed
        ? () => protection()
        : toggle;
    if (!connected) {
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          brand,
          const SizedBox(height: 32),
          Text(
            label,
            style: const TextStyle(fontSize: 32, fontWeight: FontWeight.w800),
          ),
          const SizedBox(height: 12),
          Text(hint, style: TextStyle(color: muted, height: 1.5)),
          const SizedBox(height: 28),
          ElevatedButton.icon(
            focusNode: panes.action,
            autofocus: true,
            style: ElevatedButton.styleFrom(
              shape: cut,
              minimumSize: const Size(0, 56),
              padding: const EdgeInsets.symmetric(horizontal: 12),
              foregroundColor: ink,
              backgroundColor: Colors.white.withValues(
                alpha: Theme.of(context).brightness == Brightness.dark
                    ? .14
                    : .68,
              ),
              surfaceTintColor: Colors.transparent,
              shadowColor: Colors.black.withValues(alpha: .28),
              elevation: 4,
            ),
            onPressed: press,
            icon: Icon(
              managed
                  ? Icons.shield_outlined
                  : Icons.power_settings_new_rounded,
            ),
            label: Text(
              actionLabel,
              style: const TextStyle(fontSize: 18, fontWeight: FontWeight.w600),
            ),
          ),
          if (missingReport)
            const Padding(
              padding: EdgeInsets.only(top: 16),
              child: Text('状态同步中'),
            ),
        ],
      );
    }
    final large = widget.tv || MediaQuery.sizeOf(context).shortestSide >= 600;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (large) ...[brand, const SizedBox(height: 16)],
        Row(
          children: [
            if (!large) ...[
              Image.asset(
                'assets/brand-${Theme.of(context).brightness == Brightness.dark ? 'dark' : 'light'}.png',
                width: 40,
                height: 40,
                semanticLabel: 'Xtrim',
              ),
              const SizedBox(width: 8),
            ],
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(
                    label,
                    style: const TextStyle(
                      fontSize: 20,
                      fontWeight: FontWeight.w800,
                    ),
                  ),
                  Text(network, style: TextStyle(fontSize: 13, color: muted)),
                ],
              ),
            ),
            OutlinedButton(
              focusNode: panes.action,
              autofocus: true,
              onPressed: press,
              style: OutlinedButton.styleFrom(
                shape: cut,
                padding: const EdgeInsets.symmetric(horizontal: 10),
                minimumSize: const Size(0, 44),
              ),
              child: Text(actionLabel),
            ),
            if (!large)
              IconButton(
                tooltip: '设置',
                onPressed: busy ? null : openSettings,
                icon: const Icon(Icons.settings_outlined),
              ),
          ],
        ),
        Wrap(
          alignment: WrapAlignment.spaceBetween,
          crossAxisAlignment: WrapCrossAlignment.center,
          spacing: 12,
          children: [
            TextButton.icon(
              onPressed: () => copy(address),
              iconAlignment: IconAlignment.end,
              style: TextButton.styleFrom(
                padding: EdgeInsets.zero,
                foregroundColor: muted,
              ),
              icon: const Icon(Icons.content_copy_rounded, size: 14),
              label: Text(
                address,
                style: const TextStyle(
                  fontFeatures: [FontFeature.tabularFigures()],
                ),
              ),
            ),
            if (down != null && up != null)
              Wrap(
                spacing: 12,
                children: [readout('接收', down, ink), readout('发送', up, ink)],
              ),
          ],
        ),
      ],
    );
  }

  Widget get exitPicker => panel(
    ListTile(
      onTap: busy ? null : chooseExit,
      leading: const Icon(Icons.logout_rounded),
      title: const Text('出口节点', style: TextStyle(fontWeight: FontWeight.w600)),
      subtitle: Text(exitName, maxLines: 1, overflow: TextOverflow.ellipsis),
      trailing: const Icon(Icons.unfold_more_rounded),
    ),
  );

  Widget deviceRow(Device d, bool split) {
    final active = d.active;
    return InkWell(
      key: ValueKey(d.ip),
      onTap: () => details(d, split: split),
      child: Builder(
        builder: (context) {
          // Keep the remote's selection distinct from a peer's online state.
          final selected = widget.tv
              ? Focus.of(context).hasFocus
              : split && inspected == d.ip;
          final ink = selected
              ? Theme.of(context).colorScheme.surface
              : this.ink;
          final muted = selected ? ink : this.muted;
          return ColoredBox(
            color: selected ? this.ink : Colors.transparent,
            child: Padding(
              padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 16),
              child: Row(
                children: [
                  Container(
                    padding: const EdgeInsets.all(8),
                    decoration: BoxDecoration(
                      color: active ? ink.withValues(alpha: .08) : null,
                      border: Border.all(color: ink.withValues(alpha: .16)),
                      borderRadius: BorderRadius.circular(6),
                    ),
                    child: Icon(
                      Icons.devices_outlined,
                      color: active ? ink : muted,
                      size: 20,
                    ),
                  ),
                  const SizedBox(width: 12),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(
                          d.name,
                          style: TextStyle(
                            fontWeight: FontWeight.w600,
                            fontSize: 15,
                            color: active ? ink : muted,
                          ),
                        ),
                        const SizedBox(height: 4),
                        Text(
                          d.ip,
                          style: TextStyle(
                            fontSize: 13,
                            color: muted,
                            fontFeatures: const [FontFeature.tabularFigures()],
                          ),
                        ),
                      ],
                    ),
                  ),
                  Column(
                    crossAxisAlignment: CrossAxisAlignment.end,
                    children: [
                      Text(
                        route(d),
                        style: TextStyle(
                          color: active ? ink : muted,
                          fontSize: 13,
                        ),
                      ),
                      if (active && d.latency != null)
                        Text(
                          '${d.latency} ms',
                          style: TextStyle(color: muted, fontSize: 13),
                        ),
                    ],
                  ),
                  const SizedBox(width: 4),
                  Icon(Icons.chevron_right, color: muted, size: 18),
                ],
              ),
            ),
          );
        },
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final count = devices.where((d) => d.active).length;
    final top = MediaQuery.viewPaddingOf(context).top;
    final portrait = MediaQuery.orientationOf(context) == Orientation.portrait;
    final stage = LinkStage(key: stageKey, online: online, child: connection);
    final note = Text(
      hint,
      textAlign: TextAlign.center,
      style: TextStyle(fontSize: 13, color: muted),
    );
    final important =
        selected.isNotEmpty || purity || guardInactive || message.isNotEmpty;
    final status = Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        stage,
        if (connected) ...[
          const SizedBox(height: 12),
          exitPicker,
          if (important) ...[const SizedBox(height: 12), note],
        ],
      ],
    );
    final picked = devices.where((d) => d.ip == inspected).firstOrNull;
    Widget inspection(Device d) => Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Row(
          children: [
            BackButton(onPressed: () => setState(() => inspected = null)),
            Expanded(
              child: Text(
                d.name,
                style: const TextStyle(
                  fontSize: 22,
                  fontWeight: FontWeight.w700,
                ),
              ),
            ),
          ],
        ),
        ...deviceContent(d, (action) {
          setState(() => inspected = null);
          deviceAction(d, action);
        }),
      ],
    );
    List<Widget> members({bool wide = false, bool split = false}) => [
      if (wide) const SizedBox(height: 12),
      Row(
        children: [
          Transform(
            transform: Matrix4.skewX(.45),
            child: Container(
              width: 9,
              height: 8,
              color: ink,
              margin: const EdgeInsets.only(left: 4),
            ),
          ),
          const SizedBox(width: 10),
          const Expanded(
            child: Text(
              '网络设备',
              style: TextStyle(fontSize: 17, fontWeight: FontWeight.w700),
            ),
          ),
          Text(
            '$count / ${devices.length} 在线',
            style: TextStyle(color: muted, fontSize: 13),
          ),
        ],
      ),
      SizedBox(height: wide ? 24 : 12),
      if (wide && devices.isEmpty && !important)
        panel(
          Padding(
            padding: const EdgeInsets.all(24),
            child: Column(
              children: [
                Icon(Icons.devices_outlined, size: 44, color: muted),
                const SizedBox(height: 16),
                note,
              ],
            ),
          ),
        ),
      if (devices.isNotEmpty)
        panel(
          Column(
            children: [
              for (final d in devices) ...[
                if (d != devices.first)
                  Divider(
                    height: 1,
                    indent: 62,
                    color: Theme.of(context).dividerColor,
                  ),
                deviceRow(d, split),
              ],
            ],
          ),
        ),
      if (!important && (!wide || devices.isNotEmpty)) ...[
        const SizedBox(height: 16),
        note,
      ],
    ];
    final content = SafeArea(
      child: LayoutBuilder(
        builder: (context, box) {
          // Keep at least a phone-width pane for each column, even in split view.
          const margin = 16.0;
          const gap = 32.0;
          final wide =
              box.maxWidth >= 2 * (320 + margin) + gap &&
              box.maxWidth >= box.maxHeight &&
              box.maxHeight >= 440;
          if (!connected) {
            return Center(
              child: SingleChildScrollView(
                clipBehavior: Clip.none,
                padding: const EdgeInsets.all(margin),
                child: ConstrainedBox(
                  constraints: const BoxConstraints(maxWidth: 560),
                  child: status,
                ),
              ),
            );
          }
          if (!wide && picked != null) {
            return ListView(
              padding: const EdgeInsets.all(margin),
              children: [inspection(picked)],
            );
          }
          if (!wide) {
            final tablet = box.maxWidth >= 600 && box.maxHeight >= 600;
            return Align(
              alignment: Alignment.topCenter,
              child: ConstrainedBox(
                constraints: const BoxConstraints(maxWidth: 600),
                child: ListView(
                  padding: EdgeInsets.fromLTRB(
                    margin,
                    tablet ? gap : 12,
                    margin,
                    24,
                  ),
                  children: [
                    status,
                    SizedBox(height: tablet ? gap : 24),
                    ...members(wide: tablet),
                  ],
                ),
              ),
            );
          }
          return Center(
            child: ConstrainedBox(
              constraints: const BoxConstraints(maxWidth: 1200),
              child: Padding(
                padding: const EdgeInsets.symmetric(horizontal: margin),
                child: FocusTraversalGroup(
                  policy: panes,
                  child: Row(
                    crossAxisAlignment: widget.tv
                        ? CrossAxisAlignment.center
                        : CrossAxisAlignment.start,
                    children: [
                      Expanded(
                        child: SingleChildScrollView(
                          clipBehavior: Clip.none,
                          padding: const EdgeInsets.symmetric(vertical: 24),
                          child: picked == null ? status : inspection(picked),
                        ),
                      ),
                      const SizedBox(width: gap),
                      Expanded(
                        child: Focus(
                          focusNode: panes.peers,
                          child: ListView(
                            primary: false,
                            shrinkWrap: true,
                            padding: const EdgeInsets.symmetric(vertical: 24),
                            children: members(wide: true, split: !widget.tv),
                          ),
                        ),
                      ),
                    ],
                  ),
                ),
              ),
            ),
          );
        },
      ),
    );
    // iOS exposes safe insets, not island bounds. Only draw in the tall
    // portrait status bar. The controls and hit targets stay in SafeArea.
    return Scaffold(
      body: Stack(
        fit: StackFit.expand,
        children: [
          PopScope(
            canPop: picked == null || !connected,
            onPopInvokedWithResult: (popped, _) {
              if (!popped && inspected != null) {
                setState(() => inspected = null);
              }
            },
            child: content,
          ),
          if (Theme.of(context).platform == TargetPlatform.iOS &&
              portrait &&
              top >= 59)
            Positioned(
              top: top - 30 - 6,
              left: 0,
              right: 0,
              child: IgnorePointer(
                child: Center(
                  child: Image.asset(
                    'assets/XtrimWordmark.png',
                    excludeFromSemantics: true,
                    height: 12,
                    color: ink,
                    filterQuality: FilterQuality.high,
                  ),
                ),
              ),
            ),
        ],
      ),
    );
  }
}

// A transparent scene on the page itself. Only the moving layers repaint.
class LinkStage extends StatefulWidget {
  const LinkStage({super.key, required this.online, required this.child});
  final Widget child;
  final bool online;
  @override
  State<LinkStage> createState() => _LinkStageState();
}

class _LinkStageState extends State<LinkStage> {
  double tilt = 0;
  bool dragging = false;
  void reset() => setState(() {
    tilt = 0;
    dragging = false;
  });

  @override
  Widget build(BuildContext context) {
    final reduced = MediaQuery.disableAnimationsOf(context);
    final ink = Theme.of(context).colorScheme.onSurface;
    return LayoutBuilder(
      builder: (context, box) {
        final width = box.maxWidth;

        return GestureDetector(
          behavior: HitTestBehavior.opaque,
          onHorizontalDragUpdate: reduced
              ? null
              : (event) => setState(() {
                  dragging = true;
                  tilt = (tilt + event.delta.dx / (width / 2)).clamp(-1.0, 1.0);
                }),
          onHorizontalDragEnd: (_) => reset(),
          onHorizontalDragCancel: reset,
          child: Stack(
            clipBehavior: Clip.none,
            children: [
              Positioned.fill(
                left: -16,
                right: -16,
                top: -12,
                bottom: -24,
                child: ClipRect(
                  child: RepaintBoundary(
                    child: TweenAnimationBuilder<double>(
                      tween: Tween(begin: 0.0, end: widget.online ? 1.0 : 0.0),
                      duration: reduced
                          ? Duration.zero
                          : const Duration(milliseconds: 480),
                      curve: Curves.easeOutCubic,
                      builder: (_, level, _) => TweenAnimationBuilder<double>(
                        tween: Tween(end: reduced ? 0 : tilt),
                        duration: dragging || reduced
                            ? Duration.zero
                            : const Duration(milliseconds: 320),
                        curve: Curves.easeOutCubic,
                        builder: (_, angle, _) => CustomPaint(
                          painter: LinkProjection(ink, level, angle),
                        ),
                      ),
                    ),
                  ),
                ),
              ),
              widget.child,
            ],
          ),
        );
      },
    );
  }
}

class LinkProjection extends CustomPainter {
  const LinkProjection(this.ink, this.level, this.tilt);
  final Color ink;
  final double level, tilt;

  @override
  void paint(Canvas canvas, Size size) {
    final half = size.width / 2;
    final r = math.min(size.width * .39, size.height * .56);
    canvas.translate(size.width * .82, size.height * .56);
    final pen = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = .8;
    void tone(double opacity) => pen.color = ink.withValues(alpha: opacity);
    // A sparse reference plane, without a perimeter or backing surface.
    for (int i = -12; i <= 12; i++) {
      for (int j = -4; j <= 4; j++) {
        final x = i * half / 12;
        final y = j * r / 5;
        tone(.19 * (1 - x.abs() / half));
        canvas.drawCircle(Offset(x - tilt * 8, y), .45, pen);
      }
    }
    tone(.10);
    canvas.drawLine(Offset(-half, -r * .53), Offset(half, r * .53), pen);
    canvas.drawLine(Offset(0, -r * .43), Offset(0, r * .43), pen);
    canvas.save();
    canvas.translate(-tilt * r * .12, 0);
    canvas.scale(1 - .16 * tilt.abs(), 1);
    canvas.drawCircle(Offset.zero, r * .84, pen);
    for (int i = 0; i < 60; i++) {
      final a = i * math.pi / 30;
      final major = i % 5 == 0;
      tone(major ? .38 : .17);
      canvas.drawLine(
        Offset.fromDirection(a, r * (major ? .9 : .97)),
        Offset.fromDirection(a, r),
        pen,
      );
    }
    canvas.restore();

    void blade(
      double angle,
      double length,
      double thickness,
      double depth,
      double alpha,
    ) {
      canvas.save();
      canvas.translate(tilt * r * depth, 0);
      canvas.rotate(angle + tilt * .12 * depth);
      final l = r * length * (.62 + .38 * level);
      final h = r * thickness;
      final p = Path()
        ..moveTo(-l, -h)
        ..lineTo(l - h, -h)
        ..lineTo(l, h)
        ..lineTo(-l + h, h)
        ..close();
      pen.style = PaintingStyle.fill;
      tone(alpha * level * .24);
      canvas.drawPath(p, pen);
      pen.style = PaintingStyle.stroke;
      tone(.18);
      canvas.drawPath(p, pen);
      canvas.save();
      canvas.clipPath(p);
      pen.color = Color.lerp(
        ink,
        ink.computeLuminance() > .5 ? Colors.black : Colors.white,
        .85,
      )!.withValues(alpha: .06 * level);
      for (double y = -h; y < h; y += 3) {
        canvas.drawLine(Offset(-l, y), Offset(l, y), pen);
      }
      canvas.restore();
      canvas.restore();
    }

    blade(.72, .93, .064, -.23, .56);
    blade(-.32, 1.36, .15, .25, .87);
  }

  @override
  bool shouldRepaint(LinkProjection oldDelegate) =>
      oldDelegate.ink != ink ||
      oldDelegate.level != level ||
      oldDelegate.tilt != tilt;
}
