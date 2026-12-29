// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

import 'dart:math' as math;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

// Android and hardware keyboards already emit Flutter key events. iOS
// Game Controller delivers button presses separately from UIKit keyboards.
class NavigationControls extends StatefulWidget {
  const NavigationControls({super.key, required this.tv, required this.child});
  final bool tv;
  final Widget child;

  @override
  State<NavigationControls> createState() => _NavigationControlsState();
}

class _NavigationControlsState extends State<NavigationControls> {
  static const controller = BasicMessageChannel<String?>(
    'xtrim/controller',
    StringCodec(),
  );

  @override
  void initState() {
    super.initState();
    FocusManager.instance.addEarlyKeyEventHandler(handleKey);
    if (widget.tv) showFocus();
    FocusManager.instance.addHighlightModeListener(highlightChanged);
    controller.setMessageHandler((button) async {
      showFocus();
      switch (button) {
        case 'back':
          back();
        case 'select':
          final target = primaryFocus?.context;
          if (editing) {
            SystemChannels.textInput.invokeMethod<void>('TextInput.show');
          } else if (target != null) {
            Actions.maybeInvoke(target, const ActivateIntent());
          }
        default:
          for (final direction in TraversalDirection.values) {
            if (direction.name == button) {
              primaryFocus?.focusInDirection(direction);
            }
          }
      }
      return null;
    });
  }

  void highlightChanged(FocusHighlightMode mode) => setState(() {});

  void showFocus() => FocusManager.instance.highlightStrategy =
      FocusHighlightStrategy.alwaysTraditional;

  void restoreTouch() => FocusManager.instance.highlightStrategy =
      FocusHighlightStrategy.automatic;

  @override
  void dispose() {
    FocusManager.instance.removeEarlyKeyEventHandler(handleKey);
    FocusManager.instance.removeHighlightModeListener(highlightChanged);
    controller.setMessageHandler(null);
    restoreTouch();
    super.dispose();
  }

  bool get editing =>
      primaryFocus?.context?.findAncestorStateOfType<EditableTextState>() !=
      null;

  void back() {
    final target = primaryFocus?.context;
    if (target == null) return;
    if (editing && MediaQuery.viewInsetsOf(target).bottom > 0) {
      SystemChannels.textInput.invokeMethod<void>('TextInput.hide');
      return;
    }
    final navigator = Navigator.maybeOf(target);
    if (navigator != null &&
        (navigator.canPop() ||
            ModalRoute.of(target)?.popDisposition ==
                RoutePopDisposition.doNotPop)) {
      navigator.maybePop();
    } else if (Theme.of(target).platform == TargetPlatform.android) {
      SystemNavigator.pop();
    }
  }

  KeyEventResult handleKey(KeyEvent event) {
    if (event is KeyUpEvent) return KeyEventResult.ignored;
    final key = event.logicalKey;
    if (key == LogicalKeyboardKey.gameButtonB ||
        key == LogicalKeyboardKey.escape) {
      if (event is KeyDownEvent) back();
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.select ||
        key == LogicalKeyboardKey.gameButtonA ||
        key == LogicalKeyboardKey.enter ||
        key == LogicalKeyboardKey.numpadEnter) {
      // A held OK must never trigger a second command on the newly opened page.
      if (event is KeyRepeatEvent) return KeyEventResult.handled;
      if (editing &&
          (key == LogicalKeyboardKey.select ||
              key == LogicalKeyboardKey.gameButtonA)) {
        SystemChannels.textInput.invokeMethod<void>('TextInput.show');
        return KeyEventResult.handled;
      }
    }
    // Both editors are single-line. Leave left/right to the text cursor.
    if (editing &&
        (key == LogicalKeyboardKey.arrowUp ||
            key == LogicalKeyboardKey.arrowDown)) {
      primaryFocus!.focusInDirection(
        key == LogicalKeyboardKey.arrowUp
            ? TraversalDirection.up
            : TraversalDirection.down,
      );
      return KeyEventResult.handled;
    }
    return KeyEventResult.ignored;
  }

  // Only what the remote points at is light. Never during touch, where a page
  // has an autofocus target too.
  ThemeData directionalTheme(ThemeData theme) {
    final ink = theme.colorScheme.onSurface;
    final outline = BorderSide(color: ink, width: 2);
    ButtonStyle focused(ButtonStyle? base) =>
        (base ?? const ButtonStyle()).copyWith(
          side: WidgetStateBorderSide.resolveWith(
            (states) => states.contains(WidgetState.focused)
                ? outline
                : base?.side?.resolve(states),
          ),
        );
    final page = theme.scaffoldBackgroundColor;
    final quiet = Color.alphaBlend(ink.withValues(alpha: .14), page);
    WidgetStateProperty<Color> tone(Color here, Color there) =>
        WidgetStateProperty.resolveWith(
          (states) => states.contains(WidgetState.focused) ? here : there,
        );
    final cursor = ButtonStyle(
      backgroundColor: tone(ink, quiet),
      foregroundColor: tone(page, ink),
      iconColor: tone(page, ink),
      overlayColor: const WidgetStatePropertyAll(Colors.transparent),
      side: const WidgetStatePropertyAll(BorderSide.none),
    );
    return theme.copyWith(
      focusColor: ink.withValues(alpha: .22),
      iconButtonTheme: IconButtonThemeData(
        style: focused(theme.iconButtonTheme.style),
      ),
      elevatedButtonTheme: ElevatedButtonThemeData(
        style: focused(theme.elevatedButtonTheme.style),
      ),
      outlinedButtonTheme: OutlinedButtonThemeData(style: cursor),
      textButtonTheme: TextButtonThemeData(
        style: focused(theme.textButtonTheme.style),
      ),
      filledButtonTheme: FilledButtonThemeData(style: cursor),
    );
  }

  @override
  Widget build(BuildContext context) {
    final media = MediaQuery.of(context);
    final theme = Theme.of(context);
    final direct =
        widget.tv ||
        FocusManager.instance.highlightMode == FocusHighlightMode.traditional;
    final controls = Theme(
      data: direct ? directionalTheme(theme) : theme,
      child: widget.child,
    );
    if (!widget.tv) {
      return Listener(
        onPointerDown: (_) => restoreTouch(),
        child: MediaQuery(
          data: media.size.shortestSide >= 600
              ? media.copyWith(
                  textScaler: media.textScaler.clamp(minScaleFactor: 1.15),
                )
              : media,
          child: controls,
        ),
      );
    }
    // TV overscan can obscure controls along any edge.
    final horizontal = media.size.width * .05;
    final vertical = media.size.height * .05;
    final safe = EdgeInsets.fromLTRB(
      math.max(horizontal, media.padding.left),
      math.max(vertical, media.padding.top),
      math.max(horizontal, media.padding.right),
      math.max(vertical, media.padding.bottom),
    );
    return MediaQuery(
      data: media.copyWith(
        padding: safe,
        viewPadding: safe,
        textScaler: media.textScaler.clamp(minScaleFactor: 1.25),
      ),
      child: controls,
    );
  }
}
