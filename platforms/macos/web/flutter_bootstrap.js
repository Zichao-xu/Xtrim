// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
{{flutter_js}}
{{flutter_build_config}}

// The Windows client never downloads fonts. In particular a failed fallback
// request can make CanvasKit rebuild the full CJK collection every frame.
_flutter.loader.load({
  config: {fontFallbackBaseUrl: "https://fonts.xtrim.invalid/"}
});
