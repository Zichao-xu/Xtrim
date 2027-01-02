// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:async';
import 'dart:convert';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_localizations/flutter_localizations.dart';

import 'package:xtrim_ui/connection.dart';
import 'package:xtrim_ui/exit_score.dart';
import 'package:xtrim_ui/frame.dart';
import 'package:xtrim_ui/look.dart';
import 'package:xtrim_ui/stage.dart';

import 'controls.dart';
import 'invite.dart';
import 'motion.dart';

Future<void> main(List<String> args) async {
  WidgetsFlutterBinding.ensureInitialized();
  await loadLook();
  runApp(XtrimApp(tv: args.contains('tv')));
}

class XtrimApp extends StatelessWidget {
  const XtrimApp({super.key, this.tv = false});
  final bool tv;
  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([plainLook, background]),
    builder: (context, _) {
      return MaterialApp(
        title: 'Xtrim',
        debugShowCheckedModeBanner: false,
        locale: const Locale('zh', 'CN'),
        supportedLocales: const [Locale('zh', 'CN')],
        localizationsDelegates: GlobalMaterialLocalizations.delegates,
        themeMode: appearanceMode,
        theme: currentAppearance(Brightness.light),
        darkTheme: currentAppearance(Brightness.dark),
        builder: (_, child) => NavigationControls(
          tv: tv,
          child: Stage(
            motion: Motion.new,
            child: Stack(
              fit: StackFit.expand,
              children: [child!, const _Island()],
            ),
          ),
        ),
        home: Dashboard(tv: tv),
      );
    },
  );
}

/// The name, hidden behind the Dynamic Island; screenshots show it.
class _Island extends StatelessWidget {
  const _Island();

  @override
  Widget build(BuildContext context) {
    final top = MediaQuery.viewPaddingOf(context).top;
    if (Theme.of(context).platform != TargetPlatform.iOS ||
        MediaQuery.orientationOf(context) != Orientation.portrait ||
        top < 59) {
      return const SizedBox.shrink();
    }
    return Align(
      alignment: Alignment.topCenter,
      child: Padding(
        padding: EdgeInsets.only(top: top - 36),
        child: IgnorePointer(
          child: Image.asset(
            'assets/XtrimWordmark.png',
            excludeFromSemantics: true,
            height: 12,
            color: context.ink,
            filterQuality: FilterQuality.high,
          ),
        ),
      ),
    );
  }
}

typedef Device = ({
  String name,
  String ip,
  bool active,
  int? latency,
  String? exitId,
  Object? exitMetrics,
  MemberConnection? connection,
  String? path,
  String? internet,

  /// The network behind it, and whether this device is on that range itself.
  String? subnet,
  bool subnetLocal,
});

class Dashboard extends StatefulWidget {
  const Dashboard({super.key, this.tv = false});
  final bool tv;
  @override
  State<Dashboard> createState() => _DashboardState();
}

class _DashboardState extends State<Dashboard> with WidgetsBindingObserver {
  final action = FocusNode(), power = FocusNode();
  static const channel = MethodChannel('xtrim/mesh');
  static const network = '我的网络';
  Timer? timer;
  bool polling = false, busy = false, joined = false;
  bool admin = false; // this device started the network and invites the others
  bool creating = false;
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
  Device? get gateway => selected.isEmpty
      ? null
      : devices.where((d) => d.exitId == selected).firstOrNull;
  bool get noUplink =>
      connected &&
      devices.any((d) => d.connection == MemberConnection.noUplink);
  bool get searching =>
      devices.any((d) => d.connection == MemberConnection.searching);
  String? get internet {
    final peer = gateway;
    if (!connected ||
        noUplink ||
        peer == null ||
        !peer.active ||
        (peer.connection == null &&
            peer.path != 'direct' &&
            peer.path != 'relay')) {
      return null;
    }
    return peer.internet;
  }

  String get exitAdvice => purity
      ? '纯良模式会保留当前出口，请等待恢复。'
      : automatic
      ? '请等待恢复。切换出口前请先关闭自动守护。'
      : '可以等待恢复，或在“出口节点”中手动切换。';

  String? get exitStatus {
    final peer = gateway;
    if (!connected || peer == null) return null;
    if (noUplink) return '本机没网，已保留当前出口。网络恢复后会自动重连。';
    if (peer.connection == MemberConnection.searching) {
      return '未连上出口设备，正在自动重试。已保留当前选择。';
    }
    if (peer.connection == null && peer.path == 'recovering') {
      return '正在恢复与出口的连接，已保留当前选择。';
    }
    if (!peer.active) {
      return purity ? '纯良正在等待出口恢复，国内外访问均可能中断。' : '暂时无法确认与出口的连接。';
    }
    return switch (internet) {
      'offline' => '出口在线，但无法上网。$exitAdvice',
      'checking' => '正在检查出口能否上网。',
      'unknown' => '暂时无法确认出口能否上网。',
      _ => null,
    };
  }

  double? sampleTime;
  int rx = 0, tx = 0;
  double? down, up; // KB/s

  bool get running => state == 'up' || state == 'starting';
  bool get missingReport => state == 'up' && address.isEmpty;
  bool get online => state == 'up' && devices.any((d) => d.active);

  /// Off by the user's own rule. Without a trusted Wi-Fi nothing asks for that.
  bool get standby =>
      state == 'off' &&
      automatic &&
      !purity &&
      !guardInactive &&
      trusted.isNotEmpty;
  String get label {
    if (purity && !strict) return '请检查设置';
    if (standby) return '守护待命';
    if (state != 'up') {
      return switch (state) {
        'starting' => '连接中',
        'stopping' => '断开中',
        _ => '未连接',
      };
    }
    if (missingReport) return 'VPN 已启动';
    if (noUplink) return '本机没网';
    if (internet == 'offline') return '出口无法上网';
    final peer = gateway;
    if (peer?.connection == MemberConnection.searching) return '未连上出口';
    if (peer?.connection == MemberConnection.unknown) return '连接待确认';
    if (peer?.connection == null && peer?.path == 'recovering') return '正在恢复';
    if (selected.isNotEmpty && peer?.active != true) return '等待出口';
    if (!online) {
      if (searching) return '未连上其他设备';
      if (devices.any((d) => d.connection == MemberConnection.unknown)) {
        return '连接待确认';
      }
      return '等待其他设备';
    }
    return devices.any((d) => d.connection == MemberConnection.connected)
        ? '已接通'
        : '已连接';
  }

  String get hint {
    if (guardInactive) return '自动守护未运行，可能已切换到其他 VPN。请在设置中关闭后重新开启。';
    if (purity && !strict) return '纯良设置未生效。请退出纯良模式，再从出口节点重新开启。';
    if (message.isNotEmpty) return message;
    if (exitStatus case final status?) return status;
    if (noUplink) return '请检查本机网络，恢复后会自动重连。';
    if (purity) {
      if (state != 'up') return '纯良尚未连接，当前无法确认防泄漏保护。';
      if (missingReport) return '等待纯良隧道确认，暂时无法核实出口状态。';
      if (gateway == null) return '出口授权已失效。纯良保留全局路由，暂停上网。';
      return '纯良模式 · 国内外 IPv4 和系统 DNS 经 ${gateway!.name}。IPv6 不转发。';
    }
    if (state == 'starting') return '正在验证网络身份并启动 VPN。';
    if (missingReport) return '暂未收到 VPN 扩展的设备信息，正在重试。';
    if (state == 'up' && selected.isNotEmpty) {
      final peer = gateway;
      if (peer == null) return '出口授权已失效，已暂停外网 IPv4 转发。';
      return 'IPv4 和系统 DNS 经 ${peer.name}${peer.name == peer.ip ? '' : '（${peer.ip}）'}，IPv6 仍走本地。';
    }
    if (state == 'up' && admin && devices.isEmpty) {
      return '网络已建好。添加另一台设备后就能互相访问。';
    }
    if (state == 'up' && !online) return 'VPN 已启动，等待收到设备的认证数据。';
    if (online) return '仅网络成员地址通过 Xtrim。';
    if (standby) return '受信任的 Wi-Fi 下不连 VPN，离开后自动连接。';
    if (automatic) return '自动守护已开启，正在等待 VPN 连接。';
    return joined
        ? '连接后就能访问你的其他设备。'
        : widget.tv
        ? '在已连接的设备上生成邀请，再粘贴到这里。'
        : '从这台设备新建网络，或加入已有的网络。';
  }

  String route(Device d) => switch (d.connection) {
    MemberConnection.noUplink => '本机没网',
    MemberConnection.searching => '未连上',
    MemberConnection.unknown => '待确认',
    _ => switch (d.path) {
      'recovering' when d.connection == null => '正在恢复',
      _ when !d.active => d.path == null ? '待确认' : '等待连接',
      'relay' => '中继',
      'direct' => '直连',
      null when d.connection == null && d.latency != null => '直连',
      _ => d.connection == null ? '已连接' : '已接通',
    },
  };

  String memberValue(Device d) {
    if (d.exitId == selected) {
      return d.path == null && d.connection == null
          ? '出口节点'
          : '出口 · ${route(d)}';
    }
    if (d.active && d.path == 'direct' && d.latency != null) {
      return '直连 · ${d.latency} ms';
    }
    if (!d.active || d.path != null || d.connection != null) return route(d);
    return d.latency == null ? '' : '${d.latency} ms';
  }

  // A missing sample, a path change or a check in progress does not end
  // an outage. The native host marks an exit it already notified in background.
  String? warnedExit;
  DialogRoute<void>? warning;
  ScaffoldFeatureController<SnackBar, SnackBarClosedReason>? restored;
  bool get foreground {
    final life = WidgetsBinding.instance.lifecycleState;
    return life == null || life == AppLifecycleState.resumed;
  }

  void updateExitNotice({Object? notifiedExit, bool switched = false}) {
    final failed = internet == 'offline';
    if (!running || switched || failed || noUplink || gateway?.active != true) {
      restored?.close();
      restored = null;
    }
    if (!running || switched || (connected && gateway == null)) {
      warnedExit = null;
    }
    if (!failed || switched || notifiedExit == selected) {
      final route = warning;
      warning = null;
      if (route != null && route.isActive) route.navigator!.removeRoute(route);
    }
    if (warnedExit == selected && internet == 'online') {
      warnedExit = null;
      if (foreground) {
        final messenger = ScaffoldMessenger.of(context)
          ..removeCurrentSnackBar();
        final bar = messenger.showSnackBar(
          const SnackBar(
            content: Text('出口上网已恢复'),
            behavior: SnackBarBehavior.floating,
          ),
        );
        restored = bar;
        bar.closed.then((_) {
          if (restored == bar) restored = null;
        });
      }
    }
    if (!failed || warnedExit == selected) return;
    if (!foreground && notifiedExit != selected) return;
    warnedExit = selected;
    if (notifiedExit == selected) return;
    final name = gateway!.name;
    final route = DialogRoute<void>(
      context: context,
      builder: (page) => AlertDialog(
        scrollable: true,
        title: const Text('出口在线，但无法上网'),
        content: Text('当前出口是“$name”。$exitAdvice'),
        actions: [
          TextButton(
            autofocus: true,
            onPressed: () => Navigator.pop(page),
            child: const Text('知道了'),
          ),
        ],
      ),
    );
    warning = route;
    Navigator.of(context).push(route).whenComplete(() {
      if (warning == route) warning = null;
    });
  }

  /// Pages opened from here show the same state, and follow it.
  final pulse = ValueNotifier(0);

  @override
  void setState(VoidCallback change) {
    super.setState(change);
    pulse.value++;
  }

  Widget withScore(BuildContext context, Widget child, {VoidCallback? onBack}) {
    final peer = connected && ModalRoute.isCurrentOf(context) == true
        ? gateway
        : null;
    return ExitScoreOverlay(
      tv: widget.tv,
      onBack: onBack,
      score: peer == null
          ? null
          : ExitScore.read(
              peer.exitMetrics,
              name: peer.name,
              id: selected,
              connection: noUplink
                  ? MemberConnection.noUplink
                  : peer.connection,
              internet: peer.internet,
            ),
      child: child,
    );
  }

  Future<T?> open<T>(WidgetBuilder page) => Navigator.of(context).push<T>(
    MaterialPageRoute(
      builder: (_) => ListenableBuilder(
        listenable: pulse,
        builder: (context, _) => withScore(context, page(context)),
      ),
    ),
  );

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    refresh();
    timer = Timer.periodic(const Duration(seconds: 1), (_) => refresh());
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state == AppLifecycleState.resumed) {
      refresh();
    } else {
      generation++; // Discard a pending sample from before the app was paused.
    }
  }

  @override
  void dispose() {
    WidgetsBinding.instance.removeObserver(this);
    timer?.cancel();
    action.dispose();
    power.dispose();
    pulse.dispose();
    super.dispose();
  }

  String failure(Object e) => switch (e is PlatformException ? e.code : '') {
    'androidPermission' => '未获 VPN 授权，请在系统提示中允许连接。',
    'wifiPermission' => '识别受信任 Wi-Fi 需要精确位置权限。也可清空名单，让所有网络都连接 VPN。',
    'wifiLocation' => '请打开系统定位服务后重试，或清空受信任名单。',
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
    if (!foreground || busy || polling) return;
    polling = true;
    final request = generation;
    try {
      final s = await channel
          .invokeMapMethod<String, dynamic>('status')
          .timeout(const Duration(seconds: 3));
      if (!mounted || busy || request != generation) return;
      if (s == null) throw const FormatException();
      final previousExit = selected;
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
              : creating
              ? '没能新建网络，请检查 VPN 权限后重试。'
              : '没能加入。邀请只能用一次，且对方要停在“添加设备”页。请让对方重新生成一份再试。';
        } else if (s['reconnect'] == true) {
          message = '请断开再连接一次，启用新版状态同步。无需重新加入。';
        } else if (next == 'up' || message == '暂时无法读取 VPN 状态。') {
          message = '';
        }
        state = next;
        // A missing extension snapshot must not turn an outage into a new one.
        selected =
            s['selected'] as String? ??
            (next == 'up' && s['ip'] == null ? selected : '');
        core = s['core'] as String? ?? '';
        joined = next == 'up' || s['saved'] == true;
        admin = s['admin'] == true;
        address = s['reconnect'] == true ? '' : s['ip'] as String? ?? '';
        devices = [for (final p in (s['peers'] as List? ?? [])) readDevice(p)];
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
      updateExitNotice(
        notifiedExit: s['notifiedExit'],
        switched: previousExit != selected,
      );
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
        updateExitNotice();
      }
    } finally {
      polling = false;
      if (managed) pendingExit = null;
      if (mounted && state == 'off' && pendingExit != null) await toggle();
    }
  }

  Device readDevice(Map<Object?, Object?> p) {
    final connection = MemberConnection.read(p);
    final active = connection == null
        ? p['active'] == true
        : connection == MemberConnection.connected;
    return (
      name: reportedName(p['name']) ?? p['ip'] as String,
      ip: p['ip'] as String,
      active: active,
      exitId: p['exitId'] as String?,
      exitMetrics: p['exitMetrics'],
      connection: connection,
      path: p['path'] as String?,
      internet: p['internet'] as String?,
      latency: active ? p['rtt'] as int? : null,
      subnet: p['subnet'] as String?,
      subnetLocal: p['subnetLocal'] == true,
    );
  }

  Future<void> toggle() async {
    if (busy || state == 'stopping' || managed) return;
    Object? first;
    final stop = running;
    if (!stop && !joined) {
      first = widget.tv ? await invite() : await begin();
      if (!mounted || first == null || running) return;
      creating = first is! String;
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
            ? first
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
        updateExitNotice();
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

  /// The invitation to join with, or what starts a network here. A television
  /// cannot pass an invitation on, so it only joins.
  Future<Object?> begin() => open<Object>(
    (page) => Frame(
      shot: Shot.alone,
      bar: const Place('Xtrim', back: true),
      lead: const Lead('这是第一台设备吗？'),
      note: '第一台设备负责邀请其他设备，之后的设备加入它就行。首次连接时，请允许 Xtrim 添加 VPN 配置。',
      plate: Plate(
        '是，从这台开始',
        autofocus: true,
        onTap: () => Navigator.pop(page, const {'create': true}),
      ),
      rows: [
        Line(
          '不是，加入网络',
          icon: Icons.arrow_forward_rounded,
          onTap: () async {
            final code = await invite();
            if (code != null && page.mounted) Navigator.pop(page, code);
          },
        ),
      ],
    ),
  );

  Future<void> addDevice() => open<void>(
    (page) => InvitePage(
      channel: channel,
      connected: connected,
      copy: (code) => copy(code, '已复制邀请码'),
    ),
  );

  Future<String?> invite() {
    String input = '';
    String? error;
    return open<String>(
      (page) => StatefulBuilder(
        builder: (context, update) => Frame(
          shot: Shot.alone,
          bar: const Place('Xtrim', back: true),
          lead: const Lead('加入网络'),
          note: widget.tv
              ? '可用手机遥控器的键盘粘贴一次性邀请。首次连接时，请允许 Xtrim 添加 VPN 配置。'
              : '在第一台设备上点“添加设备”，把那里的邀请码粘贴到这里。首次连接时，请允许 Xtrim 添加 VPN 配置。',
          field: TextField(
            textInputAction: TextInputAction.next,
            obscureText: true,
            autocorrect: false,
            enableSuggestions: false,
            enableIMEPersonalizedLearning: false,
            onChanged: (s) => input = s.trim(),
            decoration: InputDecoration(labelText: '一次性邀请', errorText: error),
          ),
          plate: Plate(
            '加入并连接',
            autofocus: true,
            onTap: () {
              if (!RegExp(r'^4158493[6789][a-f0-9]+$').hasMatch(input) ||
                  input.length.isOdd) {
                update(() => error = '请输入完整的 Xtrim 网络邀请');
                return;
              }
              Navigator.pop(context, input);
            },
          ),
        ),
      ),
    );
  }

  Future<void> openSettings() => open<void>(
    (page) => Frame(
      shot: joined ? Shot.far : Shot.alone,
      bar: Place(joined ? network : 'Xtrim', back: true),
      scene: Scene.settings,
      lead: const Lead('设置'),
      plate: Plate(
        purity ? '纯良模式' : '自动守护',
        value: guardInactive
            ? '需要检查'
            : managed
            ? '已开启'
            : '未开启',
        autofocus: true,
        onTap: () => protection(fromSettings: true),
      ),
      rows: [
        if (joined)
          Line('网络信息', icon: Icons.arrow_forward_rounded, onTap: choose),
        ...appearanceRows(page, (builder) => open<void>(builder)),
        if (core.isNotEmpty)
          Line('AXIS 核心', value: core.replaceFirst('-dirty', '（本地构建）')),
        const SourceLink(),
      ],
    ),
  );

  Future<void> protection({bool fromSettings = false}) async {
    if (purity) {
      final leave = await open<bool>(
        (page) => Frame(
          shot: Shot.close,
          bar: const Place(network, back: true),
          lead: const Lead('纯良模式'),
          note: hint,
          plate: Plate(
            '退出纯良并断开',
            autofocus: true,
            onTap: () => Navigator.pop(page, true),
          ),
          rows: const [
            Line(
              '所有 Wi-Fi 和蜂窝网络都请求连接',
              text: '受信任名单已暂停。系统必要流量可能例外。手动关闭 VPN 后无法保护。',
            ),
            Line('退出后恢复手动控制', text: '退出后将断开 VPN 并恢复手动控制，网络可以直连。'),
          ],
        ),
      );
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
          updateExitNotice();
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
    final input = TextEditingController();
    String? error;
    await open<void>(
      (page) => StatefulBuilder(
        builder: (context, update) {
          // Takes effect at once; what the page shows is what was accepted.
          // Controls stay enabled meanwhile, or a remote would lose its place.
          Future<bool> apply(bool enabled, List<String> names) async {
            if (busy || !mounted) return false;
            generation++;
            setState(() => busy = true);
            update(() => error = null);
            try {
              await channel.invokeMethod<void>('guard', {
                'enabled': enabled,
                'trusted': names,
              });
              if (!mounted) return false;
              setState(() {
                automatic = enabled;
                trusted = names;
                message = '';
              });
              return true;
            } catch (e) {
              if (context.mounted) update(() => error = failure(e));
              return false;
            } finally {
              if (mounted) {
                setState(() => busy = false);
                await refresh();
              }
            }
          }

          Future<void> add() async {
            final name = input.text;
            if (name.trim().isEmpty || utf8.encode(name).length > 32) {
              update(() => error = '名称不能为空，最多 32 字节');
            } else if (trusted.contains(name)) {
              update(() => error = '已添加这个 Wi-Fi');
            } else if (await apply(automatic, [...trusted, name])) {
              input.clear();
            }
          }

          return Frame(
            shot: joined ? Shot.far : Shot.alone,
            bar: Place(joined ? network : 'Xtrim', back: true),
            scene: Scene.guard,
            lead: const Lead('守护设置'),
            note:
                error ??
                (joined
                    ? '受信任的 Wi-Fi 下断开 VPN，其他网络自动连接。'
                    : '请先在首页加入网络，再开启自动守护。'),
            warn: error != null,
            plate: joined
                ? null
                : Plate(
                    '返回首页',
                    icon: Icons.arrow_back_rounded,
                    autofocus: true,
                    onTap: () => Navigator.popUntil(page, (r) => r.isFirst),
                  ),
            rows: [
              if (joined) ...[
                Choice(
                  '自动守护',
                  text: '纯良模式需在设备列表中点选在线出口开启。请先关闭自动守护。',
                  value: automatic,
                  autofocus: true,
                  onChanged: (v) => apply(v, trusted),
                ),
                const SizedBox(height: 26),
                const Heading('受信任的 Wi-Fi'),
                for (final name in trusted)
                  Line(
                    name,
                    end: IconButton(
                      tooltip: '移除',
                      icon: const Icon(Icons.remove_circle_outline),
                      onPressed: () => apply(automatic, [
                        for (final other in trusted)
                          if (other != name) other,
                      ]),
                    ),
                  ),
                const Divider(height: 1, indent: Frame.indent),
                Padding(
                  padding: EdgeInsets.fromLTRB(
                    Frame.indent,
                    8,
                    Frame.edge(context),
                    0,
                  ),
                  child: TextField(
                    controller: input,
                    textInputAction: TextInputAction.done,
                    autocorrect: false,
                    enableSuggestions: false,
                    smartQuotesType: SmartQuotesType.disabled,
                    smartDashesType: SmartDashesType.disabled,
                    decoration: InputDecoration(
                      labelText: '添加 Wi-Fi 名称',
                      // A remote stops at the field and adds with its keyboard.
                      suffixIcon: ExcludeFocus(
                        child: IconButton(
                          tooltip: '添加',
                          icon: const Icon(Icons.add_rounded),
                          onPressed: add,
                        ),
                      ),
                      helperMaxLines: 4,
                      helperText: [
                        if (automatic && trusted.isEmpty)
                          '列表为空，所有网络都会自动连接 VPN。',
                        '同名 Wi-Fi 也会被信任，请避免添加常见名称。',
                        if (Theme.of(context).platform ==
                            TargetPlatform.android)
                          'Android 需要精确位置权限才能识别 Wi-Fi 名称。无法识别时仍连接 VPN。',
                      ].join('\n'),
                    ),
                    onChanged: (_) => update(() => error = null),
                    onSubmitted: (_) => add(),
                  ),
                ),
              ],
            ],
          );
        },
      ),
    );
  }

  Future<void> choose() => open<void>(
    (page) => Frame(
      shot: Shot.far,
      bar: const Place(network, back: true),
      scene: Scene.network,
      lead: address.isEmpty ? Lead(label) : Lead(address, label: '本机地址'),
      note: hint,
      plate: address.isEmpty
          ? null
          : Plate(
              '复制地址',
              icon: Icons.copy_rounded,
              autofocus: true,
              onTap: () => copy(address),
            ),
    ),
  );

  String get exitName => selected.isEmpty
      ? '不使用出口'
      : gateway?.name ?? (missingReport ? '等待确认' : '出口已失效');

  Future<void> chooseExit() async {
    final choice = await open<String>((page) {
      final options = devices.where((d) => d.exitId != null);
      final free = !managed && !busy;
      return Frame(
        shot: Shot.out,
        bar: const Place('出口节点', back: true),
        lead: Lead(selected.isEmpty ? '不使用' : exitName, label: '当前出口'),
        note: exitStatus ?? (managed ? manualHint : exitWarning),
        warn: internet == 'offline',
        // Quiet while it is already so.
        plate: Plate(
          '不使用出口',
          quiet: selected.isEmpty,
          icon: selected.isEmpty
              ? Icons.check_rounded
              : Icons.arrow_forward_rounded,
          autofocus: true,
          onTap: free ? () => Navigator.pop(page, '') : null,
        ),
        rows: [
          Heading(options.isEmpty ? '网络中还没有可用的出口节点。' : '可用出口'),
          for (final d in options)
            Line(
              d.name,
              text: d.name == d.ip ? '' : d.ip,
              mark: d.active,
              value: d.path == null && d.connection == null && d.active
                  ? ''
                  : route(d),
              icon: selected == d.exitId ? Icons.check_rounded : null,
              on: d.active && free,
              onTap: () => Navigator.pop(page, d.exitId),
            ),
        ],
      );
    });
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

  Future<void> copy(String text, [String done = '已复制地址']) async {
    await Clipboard.setData(ClipboardData(text: text));
    if (!mounted) return;
    ScaffoldMessenger.of(context)
      ..hideCurrentSnackBar()
      ..showSnackBar(
        SnackBar(content: Text(done), behavior: SnackBarBehavior.floating),
      );
  }

  List<Line> deviceLines(Device d, void Function(String) act) => [
    if (d.subnet != null)
      Line(
        '局域网 ${d.subnet}',
        text: d.subnetLocal
            ? '当前网络也用这个网段，因此直接走本地网络。如果不在家，请换用蜂窝等其他网络再访问。'
            : d.active
            ? '可直接输入这个网段里设备的局域网 IP 访问。'
            : '连接恢复后，可直接输入局域网 IP 访问。',
        value: d.subnetLocal
            ? '走本地'
            : d.active
            ? '可访问'
            : route(d),
      ),
    ...exitLines(d, act),
  ];

  List<Line> exitLines(Device d, void Function(String) act) {
    if (d.exitId == null || managed) return const [];
    final current = d.exitId == selected;
    return [
      Line(
        current ? '停用出口并重新连接' : '设为出口节点并重连',
        text: exitWarning,
        icon: Icons.arrow_forward_rounded,
        on: current || d.active,
        onTap: () => act(current ? 'clear' : 'exit'),
      ),
      if (d.active)
        Line(
          '开启纯良并重连',
          text:
              '纯良模式会在所有网络上自动连接此出口，国内也走出口。出口掉线可能断网，局域网、推送和 IPv6 可能不可用。重连期间保护有空窗。',
          icon: Icons.arrow_forward_rounded,
          onTap: () => act('purity'),
        ),
    ];
  }

  /// One device: on a page of its own, or beside the list.
  Widget device(
    Device d, {
    List<Widget>? side,
    required void Function(String) act,
  }) {
    final ms =
        online &&
            d.active &&
            (d.path == 'direct' || (d.connection == null && d.path == null))
        ? d.latency
        : null;
    final current = d.exitId == selected;
    final status = current ? memberValue(d) : route(d);
    final place = Place(
      d.name,
      state: ms == null ? '' : status,
      back: side == null,
    );
    return Frame(
      shot: Shot.close,
      side: side,
      bar: side == null ? place : bar,
      heading: place,
      tools: side == null ? null : gear,
      lead: ms == null ? Lead(status) : Lead('$ms', label: '往返延迟', unit: '毫秒'),
      note:
          (current ? exitStatus : null) ??
          (d.exitId != null && managed ? manualHint : ''),
      warn: current && internet == 'offline',
      plate: Plate(
        d.ip,
        value: '网络地址',
        icon: Icons.copy_rounded,
        autofocus: side == null,
        onTap: () => copy(d.ip),
      ),
      rows: deviceLines(d, act),
    );
  }

  Future<void> details(Device d) async {
    final action = await open<String>((page) {
      final now = devices.where((other) => other.ip == d.ip).firstOrNull;
      if (!connected || now == null) {
        return Frame(
          shot: Shot.close,
          bar: Place(d.name, back: true),
          lead: const Lead('连接待确认'),
          note: '暂时没有这台设备的连接信息。',
        );
      }
      return device(now, act: (action) => Navigator.pop(page, action));
    });
    if (mounted && action != null) await deviceAction(d, action);
  }

  Future<void> deviceAction(Device d, String action) async {
    if (action == 'purity') await switchExit(d.exitId!, protect: true);
    if (action == 'exit' && d.exitId != selected) await switchExit(d.exitId!);
    if (action == 'clear' && d.exitId == selected) await switchExit('');
  }

  String get actionLabel => purity
      ? '纯良设置'
      : automatic
      ? guardInactive
            ? '检查守护设置'
            : '守护设置'
      : running
      ? '断开连接'
      : joined
      ? '连接网络'
      : widget.tv
      ? '加入网络'
      : '开始使用';

  VoidCallback? get press => busy || state == 'stopping'
      ? null
      : managed
      ? () => protection()
      : toggle;

  Widget get bar => Row(
    children: [
      if (joined) ...[
        const SizedBox(width: Frame.indent),
        MergeSemantics(
          child: Semantics(
            label: network,
            child: Switch.adaptive(
              focusNode: power,
              value: running,
              activeTrackColor: context.live,
              activeThumbColor: context.thumb,
              onChanged: press == null ? null : (_) => press!(),
            ),
          ),
        ),
      ],
      Expanded(
        child: Place(joined ? network : 'Xtrim', state: connected ? label : ''),
      ),
    ],
  );

  Widget get gear => IconButton(
    tooltip: '设置',
    style: IconButton.styleFrom(
      foregroundColor: context.muted,
      minimumSize: const Size.square(44),
    ),
    onPressed: busy ? null : openSettings,
    icon: const Icon(Icons.settings_outlined),
  );

  Widget get waiting => Frame(
    shot: joined ? Shot.home : Shot.alone,
    bar: bar,
    tools: gear,
    lead: Lead(joined ? label : '连接你的设备'),
    note: hint,
    plate: Plate(
      actionLabel,
      focusNode: action,
      autofocus: true,
      quiet: running && !managed,
      icon: running && !managed
          ? Icons.close_rounded
          : Icons.arrow_forward_rounded,
      onTap: press,
    ),
  );

  List<Widget> members({required bool split}) => [
    Heading(
      '网络设备',
      value: devices.isEmpty
          ? ''
          : '${devices.where((d) => d.active).length} / ${devices.length} ${devices.any((d) => d.connection != null) ? '已接通' : '在线'}',
    ),
    Line(
      '这台设备',
      text: address,
      mark: !noUplink,
      chosen: split && inspected == null,
      onTap: split
          ? () => setState(() => inspected = null)
          : () => copy(address),
    ),
    for (final d in devices)
      Line(
        d.name,
        key: ValueKey(d.ip),
        text: d.name == d.ip ? '' : d.ip,
        mark: d.active,
        chosen: split && inspected == d.ip,
        value: memberValue(d),
        onTap: split
            ? () => setState(() => inspected = d.ip)
            : () => details(d),
      ),
    if (admin && !widget.tv)
      Line('添加设备', icon: Icons.add_rounded, onTap: addDevice)
    else if (!admin)
      const Line('添加设备', text: '由创建网络的那台设备邀请。', on: false),
  ];

  Widget home({required bool split}) {
    final list = members(split: split);
    final important =
        selected.isNotEmpty ||
        noUplink ||
        purity ||
        guardInactive ||
        message.isNotEmpty ||
        devices.isEmpty;
    return Frame(
      shot: Shot.home,
      side: split ? list : null,
      bar: bar,
      heading: const Place('这台设备'),
      tools: gear,
      lead: Rates(const ('接收', '发送'), down: down, up: up),
      note: important ? hint : '',
      warn: message.isNotEmpty || guardInactive || internet == 'offline',
      plate: Plate(
        '出口节点',
        value: exitName,
        focusNode: action,
        autofocus: widget.tv,
        onTap: busy ? null : chooseExit,
      ),
      rows: split
          ? [
              Line(
                address,
                text: '网络地址',
                icon: Icons.copy_rounded,
                onTap: () => copy(address),
              ),
            ]
          : list,
    );
  }

  @override
  Widget build(BuildContext context) {
    final picked = devices.where((d) => d.ip == inspected).firstOrNull;
    Stage.of(context)?.show(
      on: connected,
      busy: state == 'starting' || state == 'stopping',
      activity: state == 'starting'
          ? Activity.starting
          : !joined
          ? Activity.alone
          : state != 'up'
          ? (standby ? Activity.home : Activity.off)
          : !connected || !online
          ? Activity.waiting
          : level(up) > level(down)
          ? Activity.send
          : Activity.up,
      down: down,
      up: up,
    );
    final split = !widget.tv && Frame.wide(MediaQuery.sizeOf(context));
    if (widget.tv) {
      // A plate that could not be pressed for a moment has lost the cursor.
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (mounted &&
            FocusScope.of(this.context).focusedChild == null &&
            ModalRoute.of(this.context)!.isCurrent) {
          action.requestFocus();
        }
      });
    }
    return withScore(
      context,
      !connected
          ? waiting
          : picked == null
          ? CallbackShortcuts(
              bindings: {
                // From anywhere in a long list, without scrolling back.
                if (widget.tv)
                  const SingleActivator(LogicalKeyboardKey.arrowLeft):
                      power.requestFocus,
              },
              child: home(split: split),
            )
          : device(
              picked,
              side: split ? members(split: true) : null,
              act: (action) {
                setState(() => inspected = null);
                deviceAction(picked, action);
              },
            ),
      onBack: picked == null || !connected
          ? null
          : () => setState(() => inspected = null),
    );
  }
}
