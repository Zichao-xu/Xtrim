# 软件包

[English](README.md)

在仓库根目录运行 `sh axis.sh` 准备固定版本的引擎，再运行 `sh packages/linux.sh` 将两个 Linux 架构的压缩包生成到 `build/packages`。macOS、Linux 和 Windows 共用[客户端源文件清单](../cli/build.sh)。移动端使用[包处理适配层](../mesh/ios/packet-flow.sh)，DNS 交给操作系统。

每个平台的压缩包都包含 `xtrim`，AXIS 引擎在其中。Linux 和 OpenWrt 也提供系统软件包。

引擎、Windows 驱动和 Pro 使用的 Apple 芯片内核扩展均从 [axis.sh](../axis.sh) 指定的同一份源码编译。请配套使用同一版 Xtrim 的命令行程序和扩展。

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

后续用系统包管理器更新，正在运行的服务会自动重启。软件包无运行时依赖，需要 TUN 支持。数据保存在 `/var/lib/xtrim`，OpenWrt 使用 `/etc/xtrim`，另含 procd 服务和 `xtrim gateway`。

本源码版本的 OpenWrt 网关支持 fw4 和旧版 fw3。管理员签发出口权限后，在设备上执行 `xtrim gateway on`。fw3 的 IPv4 出口要求开启转发、默认上网接口所在区域已有地址伪装，并提供 iptables-save、iptables-restore 和 dnsmasq。默认路由经 LAN 上网时，出口权限本身不开放局域网。更换上网接口或修改权限后执行 `xtrim gateway sync`。用 `xtrim gateway off` 撤下本机网关规则。

macOS 和 Windows 用户请解压 ZIP，并将文件放在同一目录。直接下载的压缩包未签名，请对照 `SHA256SUMS` 校验。
