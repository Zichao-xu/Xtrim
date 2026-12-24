import 'dart:async';
import 'dart:convert';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_localizations/flutter_localizations.dart';

import 'controls.dart';
import 'look.dart';
import 'stage.dart';

Future<void> main(List<String> args) async {
  WidgetsFlutterBinding.ensureInitialized();
  await loadLook();
  runApp(XtrimApp(tv: args.contains('tv')));
}

class XtrimApp extends StatelessWidget {
  const XtrimApp({super.key, this.tv = false});
  final bool tv;
  @override
  Widget build(BuildContext context) => ValueListenableBuilder(
    valueListenable: plainLook,
    builder: (context, plain, _) => MaterialApp(
      title: 'Xtrim',
      debugShowCheckedModeBanner: false,
      locale: const Locale('zh', 'CN'),
      supportedLocales: const [Locale('zh', 'CN')],
      localizationsDelegates: GlobalMaterialLocalizations.delegates,
      theme: appearance(Brightness.light, plain: plain),
      darkTheme: appearance(Brightness.dark, plain: plain),
      builder: (_, child) => NavigationControls(tv: tv, child: child!),
      home: Dashboard(tv: tv),
    ),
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

class _DashboardState extends State<Dashboard> {
  final action = FocusNode();
  static const channel = MethodChannel('xtrim/mesh');

  /// The part of the connected page left open for the stage.
  static const _open = 120.0;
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
  double? down, up; // KB/s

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
                : '等待其他设备',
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
    return joined ? '连接后就能访问你的其他设备。' : '在已连接的设备上生成邀请，再粘贴到这里。';
  }

  String route(Device d) => d.exitId == selected
      ? '出口节点'
      : !d.active
      ? '离线'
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
    action.dispose();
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
          down = (received - rx) / elapsed / 1000;
          up = (sent - tx) / elapsed / 1000;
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
    if (generated != null) return '未命名设备';
    return name.isEmpty ? '未命名设备' : name;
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
    Group(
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
        if (joined)
          ListTile(
            leading: const Icon(Icons.hub_outlined),
            title: const Text('网络信息'),
            trailing: const Icon(Icons.chevron_right),
            onTap: choose,
          ),
        const LookSwitch('简洁外观', icon: Icon(Icons.contrast_rounded)),
      ],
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
                          Group(
                            children: [
                              Padding(
                                padding: const EdgeInsets.fromLTRB(
                                  16,
                                  4,
                                  16,
                                  16,
                                ),
                                child: Column(
                                  crossAxisAlignment: CrossAxisAlignment.start,
                                  children: [
                                    SwitchListTile.adaptive(
                                      activeTrackColor: context.live,
                                      activeThumbColor: context.thumb,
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
                            ],
                          ),
                          if (joined) ...[
                            const SizedBox(height: 16),
                            const Text('纯良模式需在设备列表中点选在线出口开启。请先关闭自动守护。'),
                            const SizedBox(height: 24),
                            Group(
                              children: [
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
                                        smartQuotesType:
                                            SmartQuotesType.disabled,
                                        smartDashesType:
                                            SmartDashesType.disabled,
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
                              ],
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
      Group(
        children: [
          ListTile(
            title: const Text('不使用出口'),
            trailing: selected.isEmpty
                ? Icon(Icons.check, color: context.live)
                : null,
            enabled: !managed && !busy,
            onTap: () => Navigator.pop(context, ''),
          ),
          for (final d in options)
            ListTile(
              title: Text(d.name),
              subtitle: Text(d.active ? d.ip : '${d.ip} · 离线'),
              trailing: selected == d.exitId
                  ? Icon(Icons.check, color: context.live)
                  : null,
              enabled: d.active && !managed && !busy,
              onTap: () => Navigator.pop(context, d.exitId),
            ),
        ],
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
                    fontSize: 20,
                    fontWeight: FontWeight.w600,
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

  List<Widget> deviceContent(Device d, void Function(String) finish) {
    final current = d.exitId == selected;
    return [
      Row(
        children: [
          Mark(d.active),
          const SizedBox(width: 8),
          Text(route(d), style: TextStyle(color: muted)),
        ],
      ),
      const SizedBox(height: 20),
      Group(
        children: [
          ListTile(
            title: Text(d.ip, style: context.look.figures),
            subtitle: const Text('网络地址'),
            trailing: const Icon(Icons.copy_rounded, size: 18),
            onTap: () => finish('copy'),
          ),
          Fact(
            '往返延迟',
            online && d.active && d.latency != null ? '${d.latency} 毫秒' : '暂无',
          ),
        ],
      ),
      if (d.exitId != null) ...[
        const SizedBox(height: 24),
        if (managed)
          Text(manualHint, style: TextStyle(color: muted))
        else ...[
          OutlinedButton(
            onPressed: current || d.active
                ? () => finish(current ? 'clear' : 'exit')
                : null,
            child: Text(current ? '停用出口并重新连接' : '设为出口节点并重连'),
          ),
          const SizedBox(height: 8),
          Text(
            exitWarning,
            style: TextStyle(fontSize: 13, color: muted, height: 1.5),
          ),
          if (d.active) ...[
            const SizedBox(height: 20),
            OutlinedButton(
              onPressed: () => finish('purity'),
              child: const Text('开启纯良并重连'),
            ),
            const SizedBox(height: 8),
            Text(
              '纯良模式会在所有网络上自动连接此出口，国内也走出口。出口掉线可能断网，局域网、推送和 IPv6 可能不可用。重连期间保护有空窗。',
              style: TextStyle(fontSize: 13, color: muted, height: 1.5),
            ),
          ],
        ],
      ],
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

  Color get ink => context.ink;
  Color get muted => context.muted;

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

  VoidCallback? get press => busy || state == 'stopping'
      ? null
      : managed
      ? () => protection()
      : toggle;

  /// Always on top: the switch, the network with its state, and settings.
  Widget get bar => Padding(
    padding: const EdgeInsets.fromLTRB(16, 8, 8, 8),
    child: Row(
      children: [
        if (joined) ...[
          MergeSemantics(
            child: Semantics(
              label: network,
              child: Switch.adaptive(
                value: running,
                activeTrackColor: context.live,
                activeThumbColor: context.thumb,
                onChanged: press == null ? null : (_) => press!(),
              ),
            ),
          ),
          const SizedBox(width: 12),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                const Text(
                  network,
                  style: TextStyle(fontSize: 15, fontWeight: FontWeight.w600),
                ),
                Text(label, style: TextStyle(fontSize: 13, color: muted)),
              ],
            ),
          ),
        ] else
          const Spacer(),
        IconButton(
          tooltip: '设置',
          style: IconButton.styleFrom(
            foregroundColor: muted,
            minimumSize: const Size.square(44),
          ),
          onPressed: busy ? null : openSettings,
          icon: const Icon(Icons.settings_outlined),
        ),
      ],
    ),
  );

  Widget get waiting => Moment(
    moving: state == 'starting' || state == 'stopping',
    title: joined ? label : '连接你的设备',
    text: hint,
    children: [
      if (running && !managed)
        OutlinedButton(
          focusNode: action,
          autofocus: true,
          onPressed: press,
          child: Text(actionLabel),
        )
      else
        FilledButton(
          focusNode: action,
          autofocus: true,
          onPressed: press,
          child: Text(actionLabel),
        ),
    ],
  );

  Widget deviceRow({
    required String name,
    required String ip,
    required bool active,
    required String note,
    required VoidCallback onTap,
    bool chosen = false,
  }) => InkWell(
    key: ValueKey(ip),
    onTap: onTap,
    child: Builder(
      builder: (context) {
        // The remote's cursor must be seen from across the room.
        final remote = widget.tv && Focus.of(context).hasFocus;
        final page = Theme.of(context).colorScheme.surface;
        final ink = remote ? page : this.ink;
        final muted = remote ? page : this.muted;
        return ColoredBox(
          color: remote
              ? this.ink
              : chosen
              ? ink.withValues(alpha: .1)
              : Colors.transparent,
          child: Padding(
            padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 11),
            child: Row(
              children: [
                Mark(active, color: remote ? page : null),
                const SizedBox(width: 14),
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(
                        name,
                        maxLines: 1,
                        overflow: TextOverflow.ellipsis,
                        style: TextStyle(
                          fontSize: 15,
                          fontWeight: FontWeight.w500,
                          color: active ? ink : muted,
                        ),
                      ),
                      const SizedBox(height: 2),
                      Text(
                        ip,
                        style: context.look.figures.copyWith(
                          fontSize: 13,
                          color: muted,
                        ),
                      ),
                    ],
                  ),
                ),
                const SizedBox(width: 12),
                Text(
                  note,
                  textAlign: TextAlign.end,
                  style: context.look.figures.copyWith(
                    fontSize: 13,
                    color: muted,
                  ),
                ),
              ],
            ),
          ),
        );
      },
    ),
  );

  List<Widget> members({required bool split}) {
    final important =
        selected.isNotEmpty ||
        purity ||
        guardInactive ||
        message.isNotEmpty ||
        devices.isEmpty;
    return [
      if (!context.look.plain && MediaQuery.sizeOf(context).aspectRatio < 1)
        const SizedBox(height: _open),
      Traffic(labels: ('接收', '发送'), down: down, up: up),
      const SizedBox(height: 12),
      Group(
        inverse: true,
        children: [
          if (managed)
            ListTile(
              onTap: press,
              title: Text(actionLabel),
              trailing: const Icon(Icons.chevron_right),
            ),
          ListTile(
            autofocus: widget.tv,
            onTap: busy ? null : chooseExit,
            title: const Text('出口节点'),
            trailing: Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                ConstrainedBox(
                  constraints: const BoxConstraints(maxWidth: 160),
                  child: Builder(
                    builder: (context) => Text(
                      exitName,
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                      style: TextStyle(fontSize: 14, color: context.muted),
                    ),
                  ),
                ),
                const Icon(Icons.chevron_right),
              ],
            ),
          ),
        ],
      ),
      if (important)
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 10, 16, 0),
          child: Text(
            hint,
            style: TextStyle(fontSize: 13, color: muted, height: 1.5),
          ),
        ),
      Padding(
        padding: const EdgeInsets.fromLTRB(16, 24, 16, 8),
        child: Row(
          children: [
            Expanded(
              child: Text('网络设备', style: TextStyle(fontSize: 13, color: muted)),
            ),
            if (devices.isNotEmpty)
              Text(
                '${devices.where((d) => d.active).length} / ${devices.length} 在线',
                style: TextStyle(fontSize: 13, color: muted),
              ),
          ],
        ),
      ),
      Group(
        indent: 42,
        children: [
          deviceRow(
            name: '这台设备',
            ip: address,
            active: true,
            note: '',
            onTap: () => copy(address),
          ),
          for (final d in devices)
            deviceRow(
              name: d.name,
              ip: d.ip,
              active: d.active,
              chosen: split && inspected == d.ip,
              note: d.exitId == selected
                  ? '出口节点'
                  : !d.active
                  ? '离线'
                  : d.latency == null
                  ? ''
                  : '${d.latency} ms',
              onTap: () => details(d, split: split),
            ),
        ],
      ),
    ];
  }

  Widget inspection(Device d, {required bool split}) => ListView(
    padding: const EdgeInsets.fromLTRB(22, 12, 22, 24),
    children: [
      Row(
        children: [
          if (!split)
            BackButton(onPressed: () => setState(() => inspected = null)),
          Expanded(
            child: Text(
              d.name,
              style: const TextStyle(fontSize: 20, fontWeight: FontWeight.w600),
            ),
          ),
        ],
      ),
      const SizedBox(height: 6),
      ...deviceContent(d, (action) {
        if (action != 'copy') setState(() => inspected = null);
        deviceAction(d, action);
      }),
    ],
  );

  @override
  Widget build(BuildContext context) {
    final picked = devices.where((d) => d.ip == inspected).firstOrNull;
    return Scaffold(
      body: PopScope(
        canPop: picked == null || !connected,
        onPopInvokedWithResult: (popped, _) {
          if (!popped && inspected != null) setState(() => inspected = null);
        },
        child: LayoutBuilder(
          builder: (context, box) {
            // A list and a device side by side, each at least a phone wide.
            final split =
                !widget.tv &&
                box.maxWidth >= 720 &&
                box.maxWidth >= box.maxHeight &&
                box.maxHeight >= 440;
            final Widget body;
            if (!connected) {
              body = waiting;
            } else if (!split && picked != null) {
              body = Center(
                child: ConstrainedBox(
                  constraints: const BoxConstraints(maxWidth: 600),
                  child: inspection(picked, split: false),
                ),
              );
            } else {
              final list = ListView(
                padding: const EdgeInsets.fromLTRB(16, 12, 16, 24),
                children: members(split: split),
              );
              body = split
                  ? Row(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        SizedBox(width: 380, child: list),
                        const VerticalDivider(width: 1),
                        Expanded(
                          child: picked != null
                              ? inspection(picked, split: true)
                              : Align(
                                  alignment: Alignment(
                                    0,
                                    context.look.plain ? 0 : .9,
                                  ),
                                  child: Text(
                                    '点一台设备查看详情',
                                    style: TextStyle(color: muted),
                                  ),
                                ),
                        ),
                      ],
                    )
                  : Center(
                      child: ConstrainedBox(
                        constraints: const BoxConstraints(maxWidth: 600),
                        child: list,
                      ),
                    );
            }
            final inset = MediaQuery.paddingOf(context).top;
            final size = box.biggest;
            final beside = split && connected;
            return Stage(
              on: connected,
              busy: state == 'starting' || state == 'stopping',
              down: down,
              up: up,
              size: size,
              // In the open part of an upright page, else beside the list.
              y: !connected || size.width > size.height
                  ? null
                  : inset + 64 + _open * .4,
              child: Stack(
                fit: StackFit.expand,
                children: [
                  SafeArea(
                    child: Column(
                      children: [
                        bar,
                        if (beside) const Divider(height: 1),
                        Expanded(child: body),
                      ],
                    ),
                  ),
                  // Hidden behind the Dynamic Island; screenshots show the name.
                  if (Theme.of(context).platform == TargetPlatform.iOS &&
                      size.height > size.width &&
                      inset >= 59)
                    Positioned(
                      top: inset - 36,
                      left: 0,
                      right: 0,
                      child: IgnorePointer(
                        child: Center(
                          child: Image.asset(
                            'assets/XtrimWordmark.png',
                            excludeFromSemantics: true,
                            height: 12,
                            color: context.ink,
                            filterQuality: FilterQuality.high,
                          ),
                        ),
                      ),
                    ),
                ],
              ),
            );
          },
        ),
      ),
    );
  }
}
