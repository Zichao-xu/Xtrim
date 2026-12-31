// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

/// Mesh owns reachability. Only older reports omit the field entirely.
enum MemberConnection {
  noUplink,
  searching,
  connected,
  unknown;

  static MemberConnection? read(Map<Object?, Object?> report) {
    if (!report.containsKey('connection')) return null;
    return switch (report['connection']) {
      'no-uplink' => noUplink,
      'searching' => searching,
      'connected' => connected,
      _ => unknown,
    };
  }
}
