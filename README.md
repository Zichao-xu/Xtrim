<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="branding/xtrim-dark.png">
    <img src="branding/xtrim-light.png" width="112" height="112" alt="Xtrim 图标：交错斜面与右上短线">
  </picture>
</p>

<h1 align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="branding/xtrim-wordmark-dark.png">
    <img src="branding/xtrim-wordmark-light.png" width="300" alt="Xtrim">
  </picture>
</h1>

**把自己的设备连成一个网络。** Xtrim 提供设备发现、组网和出口选择，使用 [AXIS](https://github.com/Zichao-xu/AXIS) 建立连接。

[下载 Xtrim](https://github.com/Zichao-xu/Xtrim/releases/latest) · [版本说明](docs/releases/v57.md) · [隐私说明](PRIVACY.md)

| 平台 | 使用方式 |
| --- | --- |
| iPhone、iPad | [iOS 应用](platforms/ios/README.md)，IPA 需自行签名 |
| Android 手机、平板、电视 | [Android 应用](platforms/ios/android/README.md) |
| macOS | [普通版界面](app/) 可本地构建，命令行程序可单独下载 |
| Linux、OpenWrt | [软件包与安装说明](packages/README.md) |
| Windows | [命令行程序](docs/cli.md) |

**原 Mac 用户**请前往 [Xtrim Pro](https://github.com/Zichao-xu/Xtrim-Pro)。原生 Mac 工作台、链路仪表、代理面板和内核驱动接入由该仓库维护。[v57 的 Mac 安装包](https://github.com/Zichao-xu/Xtrim/releases/tag/v57) 仍在这里。

## 从源码构建

在 macOS 或 Linux 上运行 `make all` 构建命令行程序、组网服务和固定版本的 AXIS 引擎，运行 `make test` 检查。安装 Flutter 和 Xcode 后，在 Mac 上运行 `sh app/build.sh` 构建普通版应用。

[产品定位](docs/positioning.md) · [组网设计](docs/mesh.md) · [出口选择](docs/exit-selection.md) · [许可证](LICENSE)
