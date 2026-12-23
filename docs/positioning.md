# 定位：Xtrim 是产品，AXIS 是核心

负责人于 2026-12-24 确认。

- **关系：** Xtrim 之于 AXIS，相当于 Tailscale 之于 WireGuard。AXIS 提供协议、引擎和内核态、用户态两条数据通道；Xtrim 提供使用者需要的其余一切：组网、终端程序、各平台 App、后台服务和驱动的安装、软件包与更新。
- **组成：** Xtrim 分为二进制和 App。二进制负责组网、连接、后台服务和更新，可以单独用在服务器和路由器上；App 只是它的界面，不另写一套逻辑。手机系统不允许 App 另带后台程序，因此把同一份代码编进 App。
- **取用方式：** Xtrim 固定使用某个 AXIS 版本，可以单独更新核心，更新失败自动退回。
- **命名：** 原来的 `axis` 客户端现在是 `xtrim`，组网程序是 `xtrim-mesh`；AXIS 的引擎 `axis-tun` 现在是 `axis`。三个文件放在同一个目录。
- **Mac：** 现在的 Mac 版改为 Xtrim Pro，只修严重问题。新的 Mac 版用 Flutter 开发，默认走用户态；内核驱动只放在 Pro。
- **不做迁移：** 拆分后，现有设备重新组网一次，不留兼容代码。
- **不变的标识：** 手机 App 和现有 Mac 版的系统标识，以及组网协议内部的标记。

核心一侧的决定见 AXIS 仓库的 `docs/kb/decisions/D020-core-and-product.md`。

## 目录

| 目录 | 内容 |
| --- | --- |
| `axis.sh` | 固定使用的 AXIS 版本；构建时取到 `axis/`，不提交 |
| `cli/` | `xtrim`：命令、状态界面、后台服务安装 |
| `mesh/` | `xtrim-mesh`：找设备、打洞、中继、成员和出口；`mesh/ios` 供手机 App 编入 |
| `packages/` | Linux 和 OpenWrt 安装包、软件源、WinGet |
| `platforms/`、`core/` | 现有的手机 App 和 Mac 版，位置暂时不变 |

## 还没做

- **发布：** 软件源、WinGet 和核心更新仍指向 AXIS 仓库和旧文件名（`packages/scripts` 中的 `feeds*`、`index.py`、`winget.py`、`engine-feed.sh`、`release.sh`，以及 `cli/engineupdate`）。改由 Xtrim 发布时一起切换，在此之前 AXIS 的 `core-only` 分支不能合并。
- **手机 App：** 仍使用 `platforms/ios/vendor` 固定的旧版 AXIS，之后改用 `mesh/ios` 和 `axis.sh`。
- **现有目录调整：** 等进行中的 iPhone 工作合并后，再把 Mac 版移到 `pro/`，手机 App 移到 `app/`。
- **命令重名：** Mac 版自带的 `core/cmd/xtrim` 届时改名 `xtrim-pro`。
