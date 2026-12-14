import SwiftUI

// AXIS 子页（VPN 板块的第一个出口，实验性）。
// AXIS 是内核态驱动的自研隧道协议：网络服务以子进程运行内置的 axis-tun，数据面可选内核态（macOS 内核扩展，
// DataPath = kernel）或用户态后备，用主视觉卡里的开关切换。
// 地址、路由、DNS、IPv6 与出站拦截仍由 Xtrim 管，和 WireGuard 一样；守护、暂停也同样生效。
// 与 WireGuard 不互通，需要 AXIS 服务端。AXIS 配置和 WireGuard 配置都在「配置」页，按内容自动识别。
struct AXISView: View {
    @EnvironmentObject var client: DaemonClient

    var body: some View {
        // AXIS 的协议、路径、当前配置与数据面开关并进主视觉卡，不再单独成卡
        OverviewView(showsHeader: false, exit: .axis, heroDetail: AnyView(axisDetail.environmentObject(client)))
            .task {
                await client.fetchProfiles()
                // 页面开着时定时刷新：服务升级、内核扩展装卸后，开关和说明不用重进页面就能更新
                while !Task.isCancelled {
                    await client.fetchAXIS()
                    try? await Task.sleep(for: .seconds(5))
                }
            }
    }

    // MARK: - 主视觉卡下半部分

    private var axisDetail: some View {
        VStack(alignment: .leading, spacing: WgSpace.s) {
            HStack(alignment: .center, spacing: WgSpace.s) {
                Text(verbatim: "AXIS").font(.system(size: WgType.body, weight: .semibold))
                WgTagBox(title: "实验性")
                Text(verbatim: summary)
                    .font(.system(size: WgType.body))
                    .foregroundStyle(.secondary)
                    .lineLimit(2)
                Spacer(minLength: WgSpace.m)
                dataPathPicker
            }
            if let note = kernelNote {
                Text(verbatim: note)
                    .font(.system(size: WgType.footnote))
                    .foregroundStyle(.secondary)
                    .frame(maxWidth: .infinity, alignment: .trailing)
            }
            if let paths = livePaths, !paths.isEmpty {
                section("路径") {
                    ForEach(Array(paths.enumerated()), id: \.offset) { _, path in
                        pathRow(path)
                    }
                }
            }
            HStack(spacing: WgSpace.s) {
                Text("当前配置").foregroundStyle(.secondary)
                Text(verbatim: client.activeAXISProfile ?? "—").font(.system(size: WgType.body, weight: .semibold))
                Spacer(minLength: 0)
                Text("在「配置」页导入、切换（按内容自动识别 AXIS）").foregroundStyle(.secondary)
            }
            .font(.system(size: WgType.body))
        }
    }

    /// 数据面开关：内核态（内核扩展）/ 用户态（后备）。AXIS 连着时切换会重连。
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
        .help(client.axis?.data_path == nil
              ? String(localized: "运行中的网络服务还不支持切换数据面", bundle: .wgLocalized)
              : String(localized: "内核态：数据面走 AXIS 内核扩展；用户态：axis-tun 自己收发（后备）。AXIS 连着时切换会重连。", bundle: .wgLocalized))
    }

    /// 内核态选不了时说明原因（内核扩展未加载、axis-tun 太旧）。
    private var kernelNote: String? {
        guard let axis = client.axis, axis.kernel_available == false, let note = axis.kernel_note, !note.isEmpty else { return nil }
        return String(localized: "内核态不可用：\(note)", bundle: .wgLocalized)
    }

    /// 一句话说明当前能不能用、为什么。
    private var summary: String {
        guard let axis = client.axis else {
            return client.axisError.map { String(localized: "运行中的网络服务还不支持 AXIS（\($0)）；切换到 AXIS 时会先更新网络服务", bundle: .wgLocalized) }
                ?? String(localized: "正在读取 AXIS 状态", bundle: .wgLocalized)
        }
        if !axis.bundled {
            return String(localized: "这份网络服务没有内置 axis-tun，AXIS 出口不可用", bundle: .wgLocalized)
        }
        var parts: [String] = []
        if let version = axis.version, !version.isEmpty {
            parts.append("axis-tun \(version)")
        }
        if let v = client.status?.axis_protocol_version, client.status?.tunnel_backend == "axis" {
            parts.append(String(localized: "协议版本 \(v)", bundle: .wgLocalized))
        }
        parts.append(axis.configured
                     ? String(localized: "协议仍可能变化；需要 AXIS 服务端，与 WireGuard 不互通", bundle: .wgLocalized)
                     : String(localized: "还没有选用 AXIS 配置：在「配置」页导入 wg-quick 格式的 AXIS 配置并切换到它（可写多个 Endpoint 作为多条路径）", bundle: .wgLocalized))
        return parts.joined(separator: " · ")
    }

    private var livePaths: [AXISPath]? {
        guard client.status?.tunnel_backend == "axis", client.isTunnelUp else { return nil }
        return client.status?.axis_paths
    }

    private func section<Content: View>(_ title: LocalizedStringKey, @ViewBuilder content: () -> Content) -> some View {
        VStack(alignment: .leading, spacing: WgSpace.xs) {
            Text(title)
                .font(.system(size: WgType.sub, weight: .semibold))
                .foregroundStyle(.secondary)
            VStack(spacing: WgSpace.xs) { content() }
        }
    }

    private func pathRow(_ path: AXISPath) -> some View {
        HStack(spacing: WgSpace.s) {
            Circle()
                .fill(path.state == "up" ? Color.green : (path.state == "down" ? WgInk.warn : Color.secondary))
                .frame(width: 7, height: 7)
            Text(verbatim: path.endpoint).font(WgInk.mono(.body, .regular))
            Spacer(minLength: 0)
            Text(verbatim: pathStateTitle(path.state)).foregroundStyle(.secondary)
            if let rtt = path.rtt_usec, rtt > 0 {
                Text(verbatim: String(format: "%.1f ms", Double(rtt) / 1000))
                    .font(WgInk.mono(.body, .regular))
                    .foregroundStyle(.secondary)
            }
        }
        .font(.system(size: WgType.body))
    }

    private func pathStateTitle(_ state: String) -> String {
        switch state {
        case "up": return String(localized: "可用", bundle: .wgLocalized)
        case "down": return String(localized: "不通", bundle: .wgLocalized)
        default: return String(localized: "探测中", bundle: .wgLocalized)
        }
    }
}
