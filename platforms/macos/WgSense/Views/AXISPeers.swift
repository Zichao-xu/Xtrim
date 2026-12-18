import SwiftUI

// Legacy daemons provide only addresses. Never use a reusable IP as a pin identity.
private struct PeerPins {
    static let key = "axis.pinnedMembers"
    let network: String?
    let ids: Set<String>

    init(_ roster: AXISRoster, _ value: String) {
        network = roster.network
        ids = Set(value.split(separator: ",").map(String.init))
    }

    func key(for node: AXISMember) -> String? {
        guard let network, !network.isEmpty else { return nil }
        return network + ":" + node.id
    }

    func contains(_ node: AXISMember) -> Bool {
        key(for: node).map(ids.contains) ?? false
    }

    func toggling(_ key: String) -> String {
        ids.symmetricDifference([key]).sorted().joined(separator: ",")
    }

    func ordered(_ nodes: [AXISMember]) -> [AXISMember] {
        nodes.sorted { contains($0) && !contains($1) }
    }
}

private struct PeerActions: View {
    @EnvironmentObject var client: DaemonClient
    @AppStorage(PeerPins.key) private var saved = ""
    let roster: AXISRoster
    let node: AXISMember
    var ping: (() -> Void)?
    var canPing = false
    var dismissPicker: (() -> Void)?

    var body: some View {
        let pins = PeerPins(roster, saved)
        if !node.name.isEmpty {
            Button { client.copyPeerValue(node.name) } label: {
                Label("复制设备名称", systemImage: "textformat")
                Text(verbatim: node.name)
            }
        }
        Button { client.copyPeerValue(node.ip) } label: {
            Label("复制 IPv4", systemImage: "doc.on.doc")
            Text(verbatim: node.ip)
        }
        if !node.isLocal {
            Divider()
            if let ping {
                Button(action: ping) { Label("Ping", systemImage: "waveform.path.ecg") }
                    .disabled(!canPing)
            }
            if let route = node.route, node.exit {
                let active = client.axis?.route == route
                Button {
                    dismissPicker?()
                    client.choosePeer(node, route: route, stop: active)
                } label: {
                    if active { Label("仅组网", systemImage: "stop.circle") }
                    else { Label("使用此出口", systemImage: "play.circle") }
                }.disabled(client.switchingAXISDataPath || client.switchingExit != nil)
            }
        }
        if let key = pins.key(for: node) {
            Divider()
            Button { saved = PeerPins(roster, saved).toggling(key) } label: {
                if pins.contains(node) { Label("取消置顶", systemImage: "pin.slash") }
                else { Label("置顶设备", systemImage: "pin") }
            }
        }
    }
}

private extension DaemonClient {
    func copyPeerValue(_ value: String) {
        NSPasteboard.general.clearContents()
        if NSPasteboard.general.setString(value, forType: .string) {
            showInAppToast(title: String(localized: "已复制", bundle: .wgLocalized), detail: value, symbol: "doc.on.doc")
        }
    }

    func choosePeer(_ node: AXISMember, route: String, stop: Bool) {
        Task {
            guard axis?.mesh?.exits.contains(where: { $0.id == node.id && $0.route == route }) == true,
                  !stop || axis?.route == route else { return }
            await setAXISRoute(stop ? "home" : route)
        }
    }
}

struct AXISRoutePicker: View {
    @EnvironmentObject var client: DaemonClient
    let axis: AXISStatus
    let roster: AXISRoster
    @State private var open = false
    @AppStorage(PeerPins.key) private var saved = ""
    @State private var query = ""

    var body: some View {
        Button { open = true } label: {
            HStack(spacing: WgSpace.xs) {
                if axis.usesExit {
                    if let node = axis.chosen { Text(verbatim: node.name.isEmpty ? node.ip : node.title) }
                    else { Text("不可用") }
                } else if axis.usingMesh { Text("仅组网") }
                else { Text("配置文件") }
                Image(systemName: "chevron.down").font(.system(size: WgType.micro))
            }.lineLimit(1).frame(maxWidth: WgType.body * 11)
        }
        .help("连接方式")
        .popover(isPresented: $open, arrowEdge: .bottom) {
            VStack(alignment: .leading, spacing: WgSpace.s) {
                choice("home", title: String(localized: "仅组网", bundle: .wgLocalized))
                if axis.profile_ready == true {
                    choice("profile", title: String(localized: "配置文件", bundle: .wgLocalized))
                }
                Divider()
                HStack {
                    Text("出口节点").fontWeight(.medium)
                    Text(verbatim: String(roster.exits.count)).foregroundStyle(.secondary)
                }
                TextField("搜索设备或 IP", text: $query).textFieldStyle(.roundedBorder)
                let pins = PeerPins(roster, saved)
                let matches = pins.ordered(roster.exits.filter { $0.matches(query) })
                if matches.isEmpty { Text("没有匹配的设备").foregroundStyle(.secondary) }
                else {
                    ScrollView {
                        LazyVStack(spacing: WgSpace.xs) {
                            ForEach(matches) { node in
                                if let route = node.route {
                                    choice(route, title: node.title, ip: node.ip, pinned: pins.contains(node))
                                        .contextMenu {
                                            PeerActions(roster: roster, node: node, dismissPicker: { open = false })
                                                .environmentObject(client)
                                        }
                                }
                            }
                        }
                    }.frame(height: WgType.body * CGFloat(min(matches.count, 7)) * 3.2)
                }
            }
            .font(.system(size: WgType.body)).wgPadding(.m)
            .frame(width: WgType.body * 24)
            .onDisappear { query = "" }
        }
    }

    private func choice(_ route: String, title: String, ip: String? = nil, pinned: Bool = false) -> some View {
        Button {
            open = false
            Task { await client.setAXISRoute(route) }
        } label: {
            HStack(spacing: WgSpace.s) {
                VStack(alignment: .leading, spacing: WgSpace.xs) {
                    Text(verbatim: title).lineLimit(1)
                    if let ip { Text(verbatim: ip).font(WgInk.mono(.footnote, .regular)).foregroundStyle(.secondary) }
                }
                Spacer()
                if pinned { Image(systemName: "pin.fill").foregroundStyle(.secondary) }
                if axis.route == route { Image(systemName: "checkmark") }
            }.wgPadding(.xs).contentShape(Rectangle())
        }.buttonStyle(.plain)
    }
}

struct AXISPeers: View {
    @EnvironmentObject var client: DaemonClient
    let pair: AXISRoster
    @AppStorage(PeerPins.key) private var saved = ""
    @State private var query = ""
    @State private var exitsOnly = false
    @State private var hovered: String?
    @State private var selection: String?
    @State private var probing: String?
    @State private var result: String?

    private var connected: Bool {
        client.axis?.usingMesh == true && client.currentExit == .axis &&
        client.isTunnelUp && client.status?.tunnel_backend == "axis"
    }
    private var matches: [AXISMember] {
        let rows = exitsOnly ? pair.exits : pair.devices.sorted {
            if $0.isLocal != $1.isLocal { return $0.isLocal }
            return $0.title.localizedStandardCompare($1.title) == .orderedAscending
        }
        return PeerPins(pair, saved).ordered(rows.filter { $0.matches(query) })
    }

    var body: some View {
        let list = matches
        let chosen = client.axis?.chosen?.id
        let selected = list.first { $0.id == (selection ?? chosen) } ?? list.first
        VStack(alignment: .leading, spacing: WgSpace.s) {
            HStack(spacing: WgSpace.s) {
                WgTagBox(code: "PEERS", title: "组网设备")
                Picker("组网设备", selection: $exitsOnly) {
                    (Text("全部") + Text(verbatim: "  " + String(pair.devices.count))).tag(false)
                    (Text("出口节点") + Text(verbatim: "  " + String(pair.exits.count))).tag(true)
                }.pickerStyle(.segmented).labelsHidden().fixedSize()
                Spacer()
                TextField("搜索设备或 IP", text: $query)
                    .textFieldStyle(.roundedBorder).frame(maxWidth: WgType.body * 16)
            }
            HStack(alignment: .top, spacing: WgSpace.m) {
                if let selected {
                    // 没有溢出的内层滚动区也会截住经过这里的滚轮事件。
                    let rows = ForEach(list) { node in
                        row(node, selected: selected.id == node.id, chosen: chosen == node.id)
                            .contextMenu {
                                PeerActions(roster: pair, node: node, ping: {
                                    selection = node.id
                                    result = nil
                                    probe(node)
                                }, canPing: connected && probing == nil)
                                .environmentObject(client)
                            }
                            .id(node.id)
                    }
                    ViewThatFits(in: .vertical) {
                        // 长名单保留懒加载，避免为了测高创建全部设备行。
                        if list.count <= 5 { VStack(spacing: WgSpace.xs) { rows } }
                        ScrollViewReader { reader in
                            ScrollView {
                                LazyVStack(spacing: WgSpace.xs) {
                                    rows
                                }
                            }
                            .onChange(of: saved) { _, _ in
                                reader.scrollTo(list.first?.id ?? selected.id, anchor: .top)
                            }
                            .onAppear { reader.scrollTo(selected.id, anchor: .center) }
                            .onChange(of: chosen) { _, next in
                                if let next { reader.scrollTo(next, anchor: .center) }
                            }
                        }
                    }.frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
                    .onChange(of: chosen) { _, _ in selection = nil }
                    .onChange(of: saved) { _, _ in selection = selected.id }
                    Divider()
                    let info = detail(selected).frame(maxWidth: .infinity, alignment: .leading)
                    ViewThatFits(in: .vertical) {
                        info
                        ScrollView { info }
                    }.frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top).id(selected.id)
                } else {
                    Text("没有匹配的设备").foregroundStyle(.secondary).frame(maxWidth: .infinity, maxHeight: .infinity)
                }
            }
            .frame(height: WgType.body * (pair.devices.count > 3 ? 19 : 14))
            .wgPadding(.m)
            .wgInteractiveSurface(cornerRadius: WgDesign.cardRadius)
        }
        .font(.system(size: WgType.body))
        .onChange(of: selected?.id) { _, _ in result = nil }
        .onChange(of: connected) { _, _ in result = nil }
    }

    private func row(_ node: AXISMember, selected: Bool, chosen: Bool) -> some View {
        HStack(spacing: WgSpace.xs) {
            rowLabel(node, selected: selected, chosen: chosen)
            if exitsOnly, let route = node.route {
                Button { client.choosePeer(node, route: route, stop: chosen) } label: {
                    Image(systemName: chosen ? "stop.circle.fill" : "play.circle.fill")
                        .font(.system(size: WgType.title))
                }
                .buttonStyle(.plain)
                .help(chosen ? Text("仅组网") : Text("使用此出口"))
                .accessibilityLabel(chosen ? Text("仅组网") : Text("使用此出口"))
                .disabled(client.switchingAXISDataPath || client.switchingExit != nil)
                .opacity(hovered == node.id || chosen || selected ? 1 : 0.45)
            }
        }
        .contentShape(Rectangle())
        .onHover { inside in
            if inside { hovered = node.id }
            else if hovered == node.id { hovered = nil }
        }
    }

    private func rowLabel(_ node: AXISMember, selected: Bool, chosen: Bool) -> some View {
        Button { selection = node.id } label: {
            HStack(spacing: WgSpace.s) {
                WgCircleBadge(symbol: node.isLocal ? "laptopcomputer" : node.exit ? "globe" : "desktopcomputer",
                              tint: .primary, isOn: connected && (node.isLocal || (node.handshake ?? 0) > 0))
                VStack(alignment: .leading, spacing: WgSpace.xs) {
                    Text(verbatim: node.title).fontWeight(.medium).lineLimit(1)
                    Text(verbatim: node.ip).font(WgInk.mono(.footnote, .regular)).foregroundStyle(.secondary)
                }
                Spacer(minLength: WgSpace.s)
                if PeerPins(pair, saved).contains(node) {
                    Image(systemName: "pin.fill").foregroundStyle(.secondary).help("置顶设备")
                }
                if chosen { Image(systemName: "checkmark").help("出口节点") }
                if !exitsOnly { Image(systemName: "chevron.right").foregroundStyle(.secondary) }
            }
            .wgPadding(.s)
            .background(selected ? WgInk.field : .clear, in: RoundedRectangle(cornerRadius: WgRadius.s))
            .contentShape(Rectangle())
        }.buttonStyle(.plain).accessibilityAddTraits(selected ? .isSelected : [])
    }

    private func detail(_ node: AXISMember) -> some View {
        VStack(alignment: .leading, spacing: WgSpace.s) {
            HStack(spacing: WgSpace.s) {
                Text(verbatim: node.title).font(.system(size: WgType.sub, weight: .semibold)).lineLimit(1).help(node.title)
                Spacer()
                if !node.isLocal {
                    Button("Ping") { probe(node) }.disabled(!connected || probing != nil)
                }
            }
            HStack(spacing: WgSpace.s) {
                Text(verbatim: node.ip).font(WgInk.mono(.body, .medium)).textSelection(.enabled)
                Button {
                    client.copyPeerValue(node.ip)
                } label: { Image(systemName: "doc.on.doc") }
                .buttonStyle(.plain).help("复制 IP 地址")
            }
            Group {
                if node.isLocal { Text(verbatim: "macOS · AXIS Mesh " + pair.version) }
                else if connected {
                    if let last = node.handshake {
                        let age = max(0, Int(Date().timeIntervalSince1970) - last)
                        Text("握手 \(WgFormat.age(age))")
                    } else { Text("尚未握手") }
                    Text(verbatim: "↓ \(WgFormat.size(node.rx ?? 0))   ↑ \(WgFormat.size(node.tx ?? 0))")
                        .font(WgInk.mono(.footnote, .regular))
                    if probing == node.id { ProgressView().controlSize(.small) }
                    else if let result { Text(verbatim: result) }
                } else { Text("已配对，连接后可测试延迟") }
            }.font(.system(size: WgType.footnote)).foregroundStyle(.secondary)
            if let route = node.route {
                let chosen = route == client.axis?.route
                Button {
                    client.choosePeer(node, route: route, stop: chosen)
                } label: {
                    if chosen { Text("仅组网") } else { Text("使用此出口") }
                }.disabled(client.switchingAXISDataPath || client.switchingExit != nil)
                if connected && pair.effective == route {
                    Text("使用中").font(.system(size: WgType.footnote)).foregroundStyle(.secondary)
                }
            }
            if connected {
                ForEach(Array((node.paths ?? []).enumerated()), id: \.offset) { _, path in
                    AXISView.pathChip(path)
                }
            }
        }
    }

    private func probe(_ node: AXISMember) {
        guard connected, probing == nil else { return }
        probing = node.id
        let local = pair.local
        Task {
            let ms = await Task.detached(priority: .utility) { () -> Double? in
                let ping = Process()
                ping.executableURL = URL(fileURLWithPath: "/sbin/ping")
                ping.arguments = ["-n", "-c", "1", "-W", "1500", "-t", "2", "-S", local, node.ip]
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
            probing = nil
            guard connected, (matches.first { $0.id == (selection ?? client.axis?.chosen?.id) } ?? matches.first)?.id == node.id else { return }
            result = ms.map { String(format: "Ping · %.2f ms", $0) } ?? String(localized: "无响应", bundle: .wgLocalized)
        }
    }
}
