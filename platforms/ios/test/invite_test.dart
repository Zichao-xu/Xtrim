// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'package:axis/invite.dart';
import 'package:axis/main.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:flutter/material.dart';

/// A phone's VPN, as the app sees it.
class Host {
  Host(WidgetTester tester, {this.joined = false, this.admin = false}) {
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('xtrim/mesh'),
      (call) async {
        if (call.method != 'status' && call.method != 'invitation') {
          calls.add((call.method, call.arguments));
        }
        switch (call.method) {
          case 'start':
            joined = !refuses;
            admin = joined && call.arguments is Map;
          case 'invite':
            invitation = {'state': 'preparing'};
          case 'withdraw':
            invitation = {'state': 'none'};
          case 'invitation':
            return invitation;
          case 'status':
            return {
              'state': joined ? 'up' : 'off',
              'saved': joined,
              'admin': admin,
              if (joined) 'ip': '10.0.0.1',
              if (joined) 'peers': peers,
            };
        }
        return null;
      },
    );
  }
  bool joined, admin, refuses = false;
  Map<String, String> invitation = {'state': 'none'};
  List<Map<String, Object?>> peers = [];
  final calls = <(String, Object?)>[];
}

// A page that is preparing something never settles.
Future<void> frames(WidgetTester tester) async {
  for (var i = 0; i < 8; i++) {
    await tester.pump(const Duration(milliseconds: 100));
  }
}

Future<void> later(WidgetTester tester) async {
  await tester.pump(const Duration(seconds: 1));
  await frames(tester);
}

Future<void> press(WidgetTester tester, String label) async {
  await tester.ensureVisible(find.text(label));
  await tester.tap(find.text(label));
  await frames(tester);
}

void main() {
  testWidgets('a new phone starts a network and invites the next', (
    tester,
  ) async {
    String? copied;
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      SystemChannels.platform,
      (call) async {
        if (call.method == 'Clipboard.setData') {
          copied = (call.arguments as Map)['text'] as String;
        }
        return null;
      },
    );
    final host = Host(tester);
    await tester.pumpWidget(const XtrimApp());
    await tester.pumpAndSettle();
    await press(tester, '开始使用');
    await press(tester, '是，从这台开始');
    await later(tester);
    expect(host.calls.single.$1, 'start');
    expect(host.calls.single.$2, {'create': true});
    expect(find.textContaining('网络已建好'), findsOneWidget);

    await press(tester, '添加设备');
    expect(host.calls.last, ('invite', inviteMinutes * 60));
    expect(find.text('复制邀请码'), findsNothing);
    host.invitation = {'state': 'ready', 'code': '4158493800'};
    await later(tester);
    await press(tester, '复制邀请码');
    expect(copied, '4158493800');
    expect(find.text('已复制邀请码'), findsOneWidget);
    expect(find.text('4158493800'), findsNothing);
    host.invitation = {'state': 'joined'};
    host.peers = [
      {'ip': '10.0.0.2', 'name': 'Phone', 'active': true, 'rtt': 3},
    ];
    await later(tester);
    await press(tester, '完成');
    expect(find.text('Phone'), findsOneWidget);
    expect(host.calls.last.$1, 'invite', reason: 'nothing left to withdraw');
    await tester.pumpWidget(const SizedBox.shrink());
  });

  testWidgets(
    'leaving withdraws an invitation, expiry and failure offer another',
    (tester) async {
      final host = Host(tester, joined: true, admin: true);
      await tester.pumpWidget(const XtrimApp());
      await later(tester);
      await press(tester, '添加设备');
      host.invitation = {'state': 'ready', 'code': '4158493800'};
      await later(tester);
      await tester.tap(find.byType(BackButton));
      await tester.pumpAndSettle();
      expect(host.calls.last.$1, 'withdraw');

      await press(tester, '添加设备');
      host.invitation = {'state': 'expired'};
      await later(tester);
      expect(find.text('邀请已过期'), findsOneWidget);
      await press(tester, '重新生成');
      expect(host.calls.last.$1, 'invite');
      host.invitation = {'state': 'failed'};
      await later(tester);
      expect(find.text('没能完成邀请'), findsOneWidget);

      // The connection ends while an invitation is out.
      await press(tester, '重新生成');
      host.joined = false;
      await later(tester);
      expect(find.textContaining('连接已断开'), findsOneWidget);
      await tester.pumpWidget(const SizedBox.shrink());
    },
  );

  testWidgets('an ordinary member learns who can invite', (tester) async {
    final host = Host(tester, joined: true);
    await tester.pumpWidget(const XtrimApp());
    await later(tester);
    expect(find.textContaining('由创建网络的那台设备邀请'), findsOneWidget);
    await tester.tap(find.text('添加设备'), warnIfMissed: false);
    await tester.pumpAndSettle();
    expect(host.calls, isEmpty);
    await tester.pumpWidget(const SizedBox.shrink());
  });
}
