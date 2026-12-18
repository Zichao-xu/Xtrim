import SwiftUI

// AXIS 子页（VPN 板块的第一个出口，实验性）。
// AXIS 是内核态驱动的自研隧道协议：网络服务以子进程运行内置的 axis-tun，数据面可选内核态（macOS 内核扩展，
// DataPath = kernel）或用户态后备。
// 地址、路由、DNS、IPv6 与出站拦截仍由 Xtrim 管，和 WireGuard 一样；守护、暂停也同样生效。
// 与 WireGuard 不互通，需要 AXIS 服务端。AXIS 配置和 WireGuard 配置都在「配置」页，按内容自动识别。
//
// AXIS 专属的内容按主视觉卡的结构就位，不另起一块：
//   标题旁：「实验性」标签（悬停说明协议与服务端要求）
//   状态下：axis-tun 版本 · 协议 · 当前配置
//   主操作左：用户态 / 内核态 开关
//   卡片底部：每条路径一个小标签（状态、延迟）；内核态不可用时的原因
struct AXISView: View {
    @EnvironmentObject var client: DaemonClient

    var body: some View {
        OverviewView(
            showsHeader: false,
            exit: .axis,
            heroBadge: AnyView(badge),
            heroInfo: AnyView(info.environmentObject(client)),
            heroTrailing: AnyView(dataPathPicker.environmentObject(client)),
            heroFooter: footerVisible ? AnyView(footer.environmentObject(client)) : nil
        )
        .task {
            await client.fetchProfiles()
            // 页面开着时定时刷新：服务升级、内核扩展装卸后，开关和说明不用重进页面就能更新
            while !Task.isCancelled {
                await client.fetchAXIS()
                try? await Task.sleep(for: .seconds(5))
            }
        }
    }

    // MARK: - 标题旁

    private var badge: some View {
        WgTagBox(title: "实验性")
            .help(String(localized: "AXIS 的线上协议仍可能变化；需要 AXIS 服务端，与 WireGuard 不互通", bundle: .wgLocalized))
    }

    // MARK: - 状态下的一行

    private var info: some View {
        HStack(spacing: WgSpace.xs) {
            ForEach(Array(infoParts.enumerated()), id: \.offset) { index, part in
                if index > 0 { Text(verbatim: "·").foregroundStyle(.tertiary) }
                part
            }
        }
        .font(.system(size: WgType.body))
        .foregroundStyle(.secondary)
        .lineLimit(1)
    }

    private var infoParts: [Text] {
        guard let axis = client.axis else {
            return [client.axisError != nil
                    ? Text("运行中的网络服务还不支持 AXIS；切换到 AXIS 时会先更新网络服务")
                    : Text("正在读取 AXIS 状态")]
        }
        guard axis.bundled else { return [Text("这份网络服务没有内置 axis-tun，AXIS 出口不可用")] }
        var parts: [Text] = []
        if axis.update == nil, let version = axis.version, !version.isEmpty { parts.append(Text(verbatim: "axis-tun \(version)")) }
        if let v = client.status?.axis_protocol_version, client.status?.tunnel_backend == "axis" {
            parts.append(Text("协议 \(v)"))
        }
        if let profile = client.activeAXISProfile {
            parts.append(Text("配置 ") + Text(verbatim: profile).foregroundStyle(.primary).fontWeight(.medium))
        } else {
            parts.append(Text("还没有选用 AXIS 配置：在「配置」页导入并切换"))
        }
        return parts
    }

    // MARK: - 主操作左边：数据面开关

    private var dataPathPicker: some View {
        Picker("数据面", selection: Binding(
            get: { client.axis?.data_path ?? "userspace" },
            set: { mode in Task { await client.setAXISDataPath(mode) } }
        )) {
            Text("用户态").tag("userspace")
            Text("内核态").tag("kernel")
        }
        .pickerStyle(.segmented)
        .labelsHidden()
        .fixedSize()
        .disabled(client.axis?.data_path == nil || client.switchingAXISDataPath)
        .help(pickerHelp)
    }

    private var pickerHelp: String {
        if client.axis?.data_path == nil {
            return String(localized: "运行中的网络服务还不支持切换数据面", bundle: .wgLocalized)
        }
        return String(localized: "内核态：数据面走 AXIS 内核扩展；用户态：axis-tun 自己收发（后备）。AXIS 连着时切换会重连。", bundle: .wgLocalized)
    }

    // MARK: - 卡片底部

    private var footerVisible: Bool { client.axis?.update != nil || !(livePaths ?? []).isEmpty || kernelNote != nil }

    private var footer: some View {
        VStack(alignment: .leading, spacing: WgSpace.s) {
            if let update = client.axis?.update {
                let busy = client.checkingEngine || ["checking", "downloading"].contains(update.state)
                HStack(spacing: WgSpace.s) {
                    if busy {
                        ProgressView().controlSize(.small)
                    } else {
                        Image(systemName: "arrow.triangle.2.circlepath")
                            .foregroundStyle(.secondary)
                    }
                    VStack(alignment: .leading, spacing: WgSpace.xs) {
                        HStack(spacing: WgSpace.xs) {
                            Text("AXIS 引擎")
                            Text(verbatim: update.current).font(WgInk.mono(.footnote, .regular))
                            if let next = update.pending ?? update.latest, next != update.current {
                                Image(systemName: "arrow.right")
                                Text(verbatim: next).font(WgInk.mono(.footnote, .regular))
                            }
                        }
                        updateMessage(update, busy: busy)
                            .foregroundStyle(.secondary)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    Spacer(minLength: WgSpace.s)
                    Button("检查更新") { Task { await client.checkAXISUpdate() } }
                        .disabled(busy)
                }
                .font(.system(size: WgType.footnote))
            }
            if client.axis?.needs_pairing == true {
                Text("请在配置页导入已配对的 AXIS v8 配置")
                    .font(.system(size: WgType.footnote)).foregroundStyle(WgInk.warn)
            }
            if !(livePaths ?? []).isEmpty || kernelNote != nil { pathFooter }
        }
    }

    private func updateMessage(_ value: AXISEngineUpdate, busy: Bool) -> Text {
        if value.state == "downloading" { return Text("正在下载并验证更新") }
        if busy { return Text("正在检查更新") }
        switch value.state {
        case "invalid": return Text("验证失败，已保留当前版本")
        case "storage": return Text("无法保存更新，请检查磁盘空间")
        case "incompatible": return Text("新版需要适配，请先检查客户端和驱动")
        case "rollback": return Text("新版启动失败，已回退")
        case "offline", "stale": return Text("无法检查 AXIS 更新，请稍后重试")
        case "ready": return Text("已验证，下次连接时更新")
        case "installed": return Text("更新成功")
        case "current": return Text("已是最新版本")
        default: return Text("每天自动检查预览版更新")
        }
    }

    private var pathFooter: some View {
        HStack(alignment: .center, spacing: WgSpace.s) {
            ForEach(Array((livePaths ?? []).enumerated()), id: \.offset) { _, path in
                pathChip(path)
            }
            Spacer(minLength: WgSpace.m)
            if let note = kernelNote {
                Text(verbatim: note)
                    .font(.system(size: WgType.footnote))
                    .foregroundStyle(.secondary)
                    .lineLimit(2)
                    .multilineTextAlignment(.trailing)
            }
        }
    }

    private var livePaths: [AXISPath]? {
        guard client.status?.tunnel_backend == "axis", client.isTunnelUp else { return nil }
        return client.status?.axis_paths
    }

    /// 一条路径：状态点 + 地址 + 延迟（单路径时 AXIS 不测延迟，就不显示）。
    private func pathChip(_ path: AXISPath) -> some View {
        HStack(spacing: WgSpace.xs) {
            Circle()
                .fill(path.state == "up" ? Color.green : (path.state == "down" ? WgInk.warn : Color.secondary))
                .frame(width: 6, height: 6)
            Text(verbatim: path.endpoint).font(WgInk.mono(.footnote, .regular))
            if let rtt = path.rtt_usec, rtt > 0 {
                Text(verbatim: String(format: "%.1f ms", Double(rtt) / 1000))
                    .font(WgInk.mono(.footnote, .regular))
                    .foregroundStyle(.secondary)
            }
        }
        .wgPadding(.horizontal, .s)
        .wgPadding(.vertical, .xs)
        .background(Capsule().fill(WgInk.field))
        .overlay(Capsule().strokeBorder(WgInk.rule))
        .help(pathStateTitle(path.state))
    }

    private func pathStateTitle(_ state: String) -> String {
        switch state {
        case "up": return String(localized: "路径可用", bundle: .wgLocalized)
        case "down": return String(localized: "路径不通", bundle: .wgLocalized)
        default: return String(localized: "路径探测中", bundle: .wgLocalized)
        }
    }

    /// 内核态选不了时说明原因（内核扩展未加载、axis-tun 太旧）。
    private var kernelNote: String? {
        guard let axis = client.axis, axis.kernel_available == false, let note = axis.kernel_note, !note.isEmpty else { return nil }
        return String(localized: "内核态不可用：\(note)", bundle: .wgLocalized)
    }
}
