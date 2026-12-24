# Xtrim 品牌图标

项目首页和 App 使用同一对 1024 × 1024 的 PBR 正面母图。深色版 [xtrim-dark.png](xtrim-dark.png) 用橙色短线，浅色版 [xtrim-light.png](xtrim-light.png) 用朱红短线。两图均为 sRGB，图形贴边，四角透明，无摄影棚背景。替换时保留两款各自的中心切口和高光。

在仓库根目录运行

```sh
xcrun swift branding/GenerateAppIcon.swift
xcrun swift branding/GenerateAppIcon.swift --check
```

- 新版 Mac 与 Mac Pro 的 Dock 和 Finder 共用深色母图，保留系统图标留白。新版 Mac 与移动端共用应用内图标。Mac Pro 主窗口与关于页通过 WgBrandIcon 跟随外观。出口选择器使用深色母图提取的单色剪影。
- iPhone 和 iPad 的 AppIcon 与启动图使用不透明深色方图，桌面圆角由系统裁切。
- iOS 与 Android 应用内使用共享的明暗两张图。Android 启动图标与电视横幅引用同一张深色图。
- 菜单栏、Widget 和 VPN 的盾牌表示连接状态，独立于品牌图标。

构建 macOS 后运行 [外观回归](../tests/branding/README.md)，并用 [配图工具](../docs/images/README.md) 更新首页预览。桌面、通知和电视启动器的显示效果需另行实机检查。
