# 定位：Xtrim 是产品，AXIS 是核心

负责人于 2026-12-24 确认。尚未搬迁的部分，仍以现有位置为准。

- **关系：** Xtrim 之于 AXIS，相当于 Tailscale 之于 WireGuard。AXIS 提供协议、引擎和内核态、用户态两条数据通道；Xtrim 提供使用者需要的其余一切：组网、终端程序、各平台 App、后台服务和驱动的安装、软件包与更新。
- **取用方式：** Xtrim 固定使用某个 AXIS 版本，可以单独更新核心，更新失败自动退回。
- **命名：** 现在的 `axis` 程序（客户端加组网）将更名为 `xtrim`；AXIS 的引擎 `axis-tun` 将更名为 `axis`。
- **Mac：** 现在的 Mac 版改为 Xtrim Pro，只修严重问题。新的 Mac 版用 Flutter 开发，默认走用户态；内核驱动只放在 Pro。
- **不做迁移：** 拆分后，现有设备重新组网一次，不留兼容代码。
- **不变的标识：** 手机 App 和现有 Mac 版的系统标识，以及组网协议内部的标记。

核心一侧的决定见 AXIS 仓库的 `docs/kb/decisions/D020-core-and-product.md`。
