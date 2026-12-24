# 软件包

[English](README.md)

每个平台的压缩包都包含 `xtrim`、`xtrim-mesh` 和 `axis`。Linux 和 OpenWrt 也提供系统软件包。

## 安装

每台设备只需配置一次。请先检查脚本，安装 wget 和 CA 证书后以 root 身份运行。

```sh
wget -O /tmp/xtrim-setup.sh https://zichao-xu.github.io/Xtrim/setup.sh && sh /tmp/xtrim-setup.sh
```

脚本会核对公钥、添加软件源并刷新索引。

| 系统 | 架构 | 安装 |
| --- | --- | --- |
| Debian, Ubuntu | amd64, arm64 | `apt install xtrim` |
| Fedora 等 RPM 系统 | x86_64, aarch64 | `dnf install xtrim` 或 `yum install xtrim` |
| Arch Linux | x86_64, aarch64 | `pacman -Syu xtrim` |
| Alpine Linux | x86_64, aarch64 | `apk add xtrim` |
| OpenWrt | x86_64, aarch64_cortex-a53 | `opkg install xtrim` 或 `apk add xtrim` |

后续用系统包管理器更新。软件包无运行时依赖，需要 TUN 支持。数据保存在 `/var/lib/xtrim`，OpenWrt 使用 `/etc/xtrim`，另含 procd 服务和 `xtrim gateway`。

macOS 和 Windows 用户请解压 ZIP，并将文件放在同一目录。直接下载的压缩包未签名，请对照 `SHA256SUMS` 校验。
