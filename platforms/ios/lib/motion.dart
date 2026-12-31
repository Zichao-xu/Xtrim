// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:xtrim_ui/drawing.dart';
import 'package:xtrim_ui/look.dart';

import 'package:xtrim_ui/surface.dart';

class Motion extends StatelessWidget {
  Motion(this.drawing, this.style) : super(key: ValueKey(style));
  final Drawing drawing;
  final Background style;
  @override
  Widget build(BuildContext context) =>
      DrawingSurface(drawing, style, (name, attach) {
        const type = 'xtrim/background';
        const codec = StandardMessageCodec();
        void created(int id) => attach(MethodChannel('$type/$id'));
        return Theme.of(context).platform == TargetPlatform.iOS
            ? UiKitView(
                viewType: type,
                creationParams: name,
                creationParamsCodec: codec,
                onPlatformViewCreated: created,
              )
            : AndroidView(
                viewType: type,
                creationParams: name,
                creationParamsCodec: codec,
                onPlatformViewCreated: created,
              );
      });
}
