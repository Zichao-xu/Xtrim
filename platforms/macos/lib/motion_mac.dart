// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:xtrim_ui/drawing.dart';
import 'package:xtrim_ui/look.dart';

import 'package:xtrim_ui/surface.dart';

Widget desktopMotion(Drawing drawing, Background style) => DrawingSurface(
  drawing,
  style,
  (name, attach) => AppKitView(
    viewType: 'xtrim/background',
    creationParams: name,
    creationParamsCodec: const StandardMessageCodec(),
    onPlatformViewCreated: (id) =>
        attach(MethodChannel('xtrim/background/$id')),
  ),
);
