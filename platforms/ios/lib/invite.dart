// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:async';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:xtrim_ui/frame.dart';
import 'package:xtrim_ui/stage.dart';

/// How long an invitation lasts, as on a computer.
const inviteMinutes = 10;

/// Adds a device. The VPN offers the invitation until this page is left.
class InvitePage extends StatefulWidget {
  const InvitePage({
    super.key,
    required this.channel,
    required this.connected,
    required this.copy,
  });
  final MethodChannel channel;
  final bool connected;
  final void Function(String code) copy;

  @override
  State<InvitePage> createState() => _InvitePageState();
}

class _InvitePageState extends State<InvitePage> {
  String state = 'preparing', code = '';
  Timer? timer;
  bool asking = false;

  @override
  void initState() {
    super.initState();
    start();
  }

  @override
  void didUpdateWidget(InvitePage old) {
    super.didUpdateWidget(old);
    // The invitation ended with the connection.
    if (!widget.connected && (state == 'preparing' || state == 'ready')) {
      timer?.cancel();
      state = 'failed';
    }
  }

  @override
  void dispose() {
    timer?.cancel();
    if (state == 'preparing' || state == 'ready') {
      widget.channel.invokeMethod<void>('withdraw').ignore();
    }
    super.dispose();
  }

  Future<void> start() async {
    setState(() {
      state = 'preparing';
      code = '';
    });
    try {
      await widget.channel.invokeMethod<void>('invite', inviteMinutes * 60);
    } on PlatformException {
      if (mounted) setState(() => state = 'failed');
      return;
    }
    if (!mounted) return;
    timer?.cancel();
    timer = Timer.periodic(const Duration(seconds: 1), (_) => poll());
  }

  Future<void> poll() async {
    if (asking) return;
    asking = true;
    try {
      final now = await widget.channel.invokeMapMethod<String, String>(
        'invitation',
      );
      if (!mounted || now == null || timer?.isActive != true) return;
      final next = now['state']!;
      setState(() {
        state = next == 'none' ? 'failed' : next;
        code = now['code'] ?? '';
      });
      if (state != 'preparing' && state != 'ready') timer?.cancel();
    } on PlatformException {
      // A single lost answer says nothing about the invitation.
    } finally {
      asking = false;
    }
  }

  Widget page(
    String lead,
    String note,
    Plate plate, [
    List<Line> rows = const [],
  ]) => Frame(
    shot: Shot.home,
    bar: const Place('添加设备', back: true),
    lead: Lead(lead),
    note: note,
    plate: plate,
    rows: rows,
  );

  @override
  Widget build(BuildContext context) => switch (state) {
    'joined' => page(
      '新设备已加入',
      '双方接通后，会出现在设备列表里。',
      Plate(
        '完成',
        icon: Icons.check_rounded,
        autofocus: true,
        onTap: () => Navigator.pop(context),
      ),
    ),
    'expired' || 'failed' => page(
      state == 'expired' ? '邀请已过期' : '没能完成邀请',
      state == 'expired'
          ? '还没有设备用过它。需要时重新生成一份。'
          : widget.connected
          ? '请确认这台设备能上网，再重新生成一份。'
          : '连接已断开，邀请随之失效。请重新连接后再添加设备。',
      Plate(
        '重新生成',
        icon: Icons.refresh_rounded,
        autofocus: true,
        onTap: widget.connected ? start : null,
      ),
    ),
    'ready' => page(
      '等待新设备',
      '1. 在新设备上打开 Xtrim，选“加入网络”。\n2. 把邀请码发过去，粘贴进去。',
      Plate(
        '复制邀请码',
        icon: Icons.copy_rounded,
        autofocus: true,
        onTap: () => widget.copy(code),
      ),
      const [
        Line(
          '只能用一次，$inviteMinutes 分钟内有效',
          text: '请只发给自己的设备。可以切到别的 App 发送，返回上一页会撤回邀请。',
        ),
      ],
    ),
    _ => page(
      '添加设备',
      '',
      const Plate('正在准备邀请码…', quiet: true, busy: true, onTap: null),
    ),
  };
}
