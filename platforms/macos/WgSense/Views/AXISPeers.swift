import SwiftUI

/// A signed roster proves membership. Live data belongs only to the active Mesh session.
struct AXISPeers: View {
    @EnvironmentObject var client: DaemonClient
    let pair: AXISMeshPair
    @State private var query = ""
    @State private var selectedLocal = false
    @State private var testing = false
    @State private var result: String?

    private var connected: Bool {
        client.axis?.usingMesh == true && client.currentExit == .axis &&
        client.isTunnelUp && client.status?.tunnel_backend == "axis"
    }
    private func address(_ local: Bool) -> String { local ? pair.local : pair.peer }
    private func name(_ local: Bool) -> String {
        local ? String(localized: "本机", bundle: .wgLocalized) : String(localized: "家庭网关", bundle: .wgLocalized)
    }
    private var matches: [Bool] {
        [true, false].filter { local in
            query.isEmpty || [name(local), address(local), local ? "macOS" : "OpenWrt"].contains { $0.localizedCaseInsensitiveContains(query) }
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: WgSpace.s) {
            HStack(spacing: WgSpace.s) {
                WgTagBox(code: "PEERS", title: "组网设备")
                Spacer()
                TextField("搜索设备或 IP", text: $query)
                    .textFieldStyle(.roundedBorder)
                    .frame(width: WgType.body * 16)
            }
            if matches.isEmpty {
                Text("没有匹配的设备")
                    .foregroundStyle(.secondary).wgPadding(.m)
            } else if let first = matches.first {
                HStack(alignment: .top, spacing: WgSpace.m) {
                    let local = matches.contains(selectedLocal) ? selectedLocal : first
                    VStack(spacing: WgSpace.xs) {
                        ForEach(matches, id: \.self) { item in
                            row(item, selected: local == item)
                        }
                    }.frame(maxWidth: .infinity, alignment: .leading)
                    Divider()
                    detail(local).frame(maxWidth: .infinity, alignment: .leading)
                }
                .fixedSize(horizontal: false, vertical: true)
                .wgPadding(.m)
                .wgInteractiveSurface(cornerRadius: WgDesign.cardRadius)
            }
        }
        .font(.system(size: WgType.body))
        .onChange(of: connected) { _, _ in result = nil }
        .onChange(of: pair) { _, _ in result = nil }
    }

    private func row(_ local: Bool, selected: Bool) -> some View {
        Button {
            selectedLocal = local
        } label: {
            HStack(spacing: WgSpace.s) {
                WgCircleBadge(symbol: local ? "laptopcomputer" : "wifi.router", tint: .primary, isOn: selected)
                VStack(alignment: .leading, spacing: WgSpace.xs) {
                    Text(verbatim: name(local)).fontWeight(.medium)
                    Text(verbatim: address(local)).font(WgInk.mono(.footnote, .regular)).foregroundStyle(.secondary)
                }
                Spacer(minLength: WgSpace.xs)
                if !local {
                    Group {
                        if connected { Text("已连接") } else { Text("未连接") }
                    }.font(.system(size: WgType.footnote)).foregroundStyle(connected ? .primary : .secondary)
                }
                Image(systemName: "chevron.right").foregroundStyle(.secondary)
            }
            .wgPadding(.s)
            .background(selected ? WgInk.field : .clear, in: RoundedRectangle(cornerRadius: WgRadius.s))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(selected ? .isSelected : [])
    }

    private func detail(_ local: Bool) -> some View {
        VStack(alignment: .leading, spacing: WgSpace.s) {
            HStack(spacing: WgSpace.s) {
                Text(verbatim: name(local)).font(.system(size: WgType.sub, weight: .semibold))
                Spacer()
                if !local {
                    Button("Ping") { probe() }
                        .disabled(!connected || testing)
                }
            }
            HStack(spacing: WgSpace.s) {
                Text(verbatim: address(local)).font(WgInk.mono(.body, .medium)).textSelection(.enabled)
                Button {
                    NSPasteboard.general.clearContents()
                    NSPasteboard.general.setString(address(local), forType: .string)
                    client.showInAppToast(title: String(localized: "已复制", bundle: .wgLocalized), detail: address(local), symbol: "doc.on.doc")
                } label: { Image(systemName: "doc.on.doc") }
                .buttonStyle(.plain).help("复制 IP 地址")
            }
            Group {
                if local {
                    Text(verbatim: "macOS · AXIS Mesh " + pair.version)
                } else if connected, let status = client.status {
                    if let age = status.last_handshake_age_seconds { Text("握手 \(WgFormat.age(age))") }
                    Text(verbatim: "↓ \(WgFormat.size(status.peer_rx_bytes ?? 0))   ↑ \(WgFormat.size(status.peer_tx_bytes ?? 0))")
                        .font(WgInk.mono(.footnote, .regular))
                    if testing { ProgressView().controlSize(.small) }
                    else if let result { Text(verbatim: result) }
                } else { Text("已配对，连接后可测试延迟") }
            }.font(.system(size: WgType.footnote)).foregroundStyle(.secondary)
        }.wgPadding(.vertical, .s)
    }

    private func probe() {
        guard connected, !testing else { return }
        testing = true
        let target = pair
        Task {
            let ms = await Task.detached(priority: .utility) { () -> Double? in
                let ping = Process()
                ping.executableURL = URL(fileURLWithPath: "/sbin/ping")
                ping.arguments = ["-n", "-c", "1", "-W", "1500", "-t", "2", "-S", target.local, target.peer]
                ping.environment = ["LC_ALL": "C"]
                let pipe = Pipe()
                ping.standardOutput = pipe
                ping.standardError = FileHandle.nullDevice
                do { try ping.run() } catch { return nil }
                ping.waitUntilExit()
                let out = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
                guard ping.terminationStatus == 0, let start = out.range(of: "time=") else { return nil }
                return Double(out[start.upperBound...].prefix { $0.isNumber || $0 == "." })
            }.value
            testing = false
            guard connected, pair == target else { return }
            result = ms.map { String(format: "Ping · %.2f ms", $0) } ?? String(localized: "无响应", bundle: .wgLocalized)
        }
    }
}
