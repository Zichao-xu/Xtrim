# Xtrim 品牌图标

项目首页和 App 图标使用同一对 1024 × 1024 的 PBR 正面母图。深色版 [xtrim-dark.png](xtrim-dark.png) 统一使用高对比度黑底、亮白双刃和橙色短线，浅色版 [xtrim-light.png](xtrim-light.png) 用朱红短线。两图均为 sRGB，图形贴边，四角透明，无摄影棚背景。替换时保留两款各自的中心切口和高光。

在仓库根目录运行

```sh
xcrun swift branding/GenerateAppIcon.swift
xcrun swift branding/GenerateAppIcon.swift --check
```

- Mac 的 Dock 和 Finder 使用深色母图，保留系统图标留白。
- iPhone 和 iPad 的 AppIcon 与启动图使用不透明深色方图，桌面圆角由系统裁切。
- Android 启动图标与电视横幅引用同一张深色图。
