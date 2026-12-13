import SwiftUI

// AXIS 子页（VPN 板块的第二个出口，实验性）。
// AXIS 是内核态驱动的自研隧道协议；本版网络服务以子进程运行内置的 axis-tun，先用它的用户态后备数据面
// （接 macOS 内核扩展是下一步）。
// 地址、路由、DNS、IPv6 与出站拦截仍由 Xtrim 管，和 WireGuard 一样；守护、暂停也同样生效。
// 与 WireGuard 不互通，需要 AXIS 服务端。配置单独存放（配置目录的 axis/ 下），不影响 WireGuard 配置。
struct AXISView: View {
    @EnvironmentObject var client: DaemonClient
    @State private var showImport = false
    @State private var pendingDelete: String?

    var body: some View {
        VStack(alignment: .leading, spacing: WgSpace.m) {
            axisCard
            OverviewView(showsHeader: false, exit: .axis)
        }
        .task { await client.fetchAXIS() }
        .sheet(isPresented: $showImport) {
            ImportConfView(heading: "导入 AXIS 配置",
                           panelTitle: String(localized: "选择 AXIS 配置文件", bundle: .wgLocalized)) { name, content in
                showImport = false
                Task { await client.importAXISProfile(name: name, content: content) }
            }
        }
        .confirmationDialog("删除这份 AXIS 配置？", isPresented: Binding(
            get: { pendingDelete != nil }, set: { if !$0 { pendingDelete = nil } }
        )) {
            Button("删除", role: .destructive) {
                if let name = pendingDelete { Task { await client.deleteAXISProfile(name) } }
                pendingDelete = nil
            }
        }
    }

    // MARK: - AXIS 卡

    private var axisCard: some View {
        VStack(alignment: .leading, spacing: WgSpace.m) {
            HStack(alignment: .center, spacing: WgSpace.m) {
                WgExitLogo(exit: .axis, size: 28)
                    .foregroundStyle(WgInk.ink)
                VStack(alignment: .leading, spacing: WgSpace.xs) {
                    HStack(spacing: WgSpace.s) {
                        Text(verbatim: "AXIS").font(.system(size: WgType.title, weight: .semibold))
                        WgTagBox(title: "实验性")
                    }
                    Text(verbatim: summary)
                        .font(.system(size: WgType.body))
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 0)
                Button("导入配置") { showImport = true }
                    .buttonStyle(.bordered)
                    .disabled(client.axis == nil)
            }

            if let paths = livePaths, !paths.isEmpty {
                section("路径") {
                    ForEach(Array(paths.enumerated()), id: \.offset) { _, path in
                        pathRow(path)
                    }
                }
            }

            if let axis = client.axis, !axis.profiles.isEmpty {
                section("AXIS 配置") {
                    ForEach(axis.profiles, id: \.self) { name in
                        profileRow(name, active: axis.active == name)
                    }
                }
            }
        }
        .wgPadding(.l)
        .frame(maxWidth: .infinity, alignment: .leading)
        .wgInteractiveSurface(cornerRadius: WgDesign.cardRadius)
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
                     : String(localized: "还没有 AXIS 配置：导入一份 wg-quick 格式的 AXIS 配置（可写多个 Endpoint 作为多条路径）", bundle: .wgLocalized))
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

    private func profileRow(_ name: String, active: Bool) -> some View {
        HStack(spacing: WgSpace.s) {
            Image(systemName: active ? "checkmark.circle.fill" : "circle")
                .foregroundStyle(active ? WgInk.ink : WgInk.ink3)
            Text(verbatim: name).font(.system(size: WgType.body, weight: active ? .semibold : .regular))
            if active {
                Text("使用中").font(.system(size: WgType.body)).foregroundStyle(.secondary)
            }
            Spacer(minLength: 0)
            if !active {
                Button("选用") { Task { await client.selectAXISProfile(name) } }
                    .buttonStyle(.borderless)
            }
            Button {
                pendingDelete = name
            } label: {
                Image(systemName: "trash")
            }
            .buttonStyle(.borderless)
            .disabled(active)
            .help(active ? String(localized: "使用中的配置不能删除，先选用另一份", bundle: .wgLocalized) : String(localized: "删除", bundle: .wgLocalized))
        }
    }
}
