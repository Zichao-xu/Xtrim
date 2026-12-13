import AppKit
import SwiftUI

// 路由器：「连接路由器」向导、「面板 → 设置」里的路由器分区、首次使用引导。
//
// 一台路由器 = 一个路由器后端（MihomoBackend）：控制器地址 + SSH。
// 向导只要填路由器地址：SSH 登进去（没配免密就用一次密码装钥匙）→ 找到 mihomo（OpenClash / Nikki / 原生）
// → 从它的配置里读出控制器端口与密钥 → 保存 → 同步配置 → 按需切到 mihomo 出口。

// MARK: - 连接路由器向导

struct RouterSetupSheet: View {
    @EnvironmentObject private var client: DaemonClient
    @Environment(\.dismiss) private var dismiss

    @State private var host = ""
    @State private var port = 22
    @State private var user = "root"
    @State private var keyPath = ""
    @State private var password = ""
    @State private var needsPassword = false
    @State private var switchAfter = true
    @State private var running = false
    @State private var finished = false
    @State private var steps: [Step] = Step.initial

    struct Step: Identifiable, Equatable {
        enum State: Equatable { case pending, running, done, failed, skipped }
        let id: Int
        let title: String
        var state: State = .pending
        var detail: String = ""

        static var initial: [Step] {
            [
                Step(id: 0, title: String(localized: "SSH 登录路由器", bundle: .wgLocalized)),
                Step(id: 1, title: String(localized: "找到 mihomo", bundle: .wgLocalized)),
                Step(id: 2, title: String(localized: "保存控制器与密钥", bundle: .wgLocalized)),
                Step(id: 3, title: String(localized: "同步配置到本机", bundle: .wgLocalized)),
                Step(id: 4, title: String(localized: "切到 mihomo 出口", bundle: .wgLocalized)),
            ]
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: WgSpace.l) {
            VStack(alignment: .leading, spacing: WgSpace.xs) {
                Text("连接路由器").font(.title2.weight(.semibold))
                Text("填一次路由器地址，Xtrim 会自动登录、找到路由器上的 mihomo（OpenClash / Nikki / 原生 mihomo），读出控制器与密钥，并把配置同步到本机。")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }

            Grid(alignment: .leading, horizontalSpacing: WgSpace.m, verticalSpacing: WgSpace.s) {
                GridRow {
                    Text("路由器地址").foregroundStyle(.secondary)
                    TextField("192.168.1.1", text: $host).textFieldStyle(.roundedBorder)
                }
                GridRow {
                    Text("SSH 用户").foregroundStyle(.secondary)
                    HStack {
                        TextField("root", text: $user).textFieldStyle(.roundedBorder).frame(width: 140)
                        Text("端口").foregroundStyle(.secondary)
                        TextField("22", value: $port, format: .number.grouping(.never))
                            .textFieldStyle(.roundedBorder).frame(width: 70)
                    }
                }
                GridRow {
                    Text("SSH 钥匙").foregroundStyle(.secondary)
                    RouterKeyPicker(keyPath: $keyPath)
                }
                if needsPassword {
                    GridRow {
                        Text("路由器密码").foregroundStyle(.secondary)
                        VStack(alignment: .leading, spacing: WgSpace.xs) {
                            SecureField("只用这一次，用来装上本机钥匙", text: $password)
                                .textFieldStyle(.roundedBorder)
                            Text("之后都用钥匙登录，密码不保存。")
                                .font(.caption).foregroundStyle(.secondary)
                        }
                    }
                }
            }
            .disabled(running)

            Toggle("完成后切到 mihomo 出口", isOn: $switchAfter)
                .toggleStyle(.checkbox)
                .disabled(running || !client.exitAvailable(.mihomo))

            VStack(alignment: .leading, spacing: WgSpace.s) {
                ForEach(steps) { step in
                    HStack(alignment: .firstTextBaseline, spacing: WgSpace.s) {
                        stepIcon(step.state).frame(width: 16)
                        VStack(alignment: .leading, spacing: WgSpace.xs) {
                            Text(verbatim: step.title)
                                .foregroundStyle(step.state == .pending ? .secondary : .primary)
                            if !step.detail.isEmpty {
                                Text(verbatim: step.detail)
                                    .font(.caption)
                                    .foregroundStyle(step.state == .failed ? WgInk.warn : .secondary)
                                    .fixedSize(horizontal: false, vertical: true)
                                    .textSelection(.enabled)
                            }
                        }
                    }
                }
            }
            .wgPadding(.m)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(Color.black.opacity(0.06), in: RoundedRectangle(cornerRadius: WgRadius.s, style: .continuous))

            HStack {
                Spacer()
                Button(finished ? "完成" : "取消") { dismiss() }
                    .keyboardShortcut(.cancelAction)
                    .disabled(running)
                if !finished {
                    Button(needsPassword ? "设置免密登录并连接" : "连接") { Task { await connect() } }
                        .buttonStyle(WgCapsuleButtonStyle(tint: WgInk.signal))
                        .keyboardShortcut(.defaultAction)
                        .disabled(running || host.trimmingCharacters(in: .whitespaces).isEmpty
                                  || (needsPassword && password.isEmpty))
                }
            }
        }
        .wgPadding(.xl)
        .frame(width: 520)
        .task { prefill() }
    }

    @ViewBuilder
    private func stepIcon(_ state: Step.State) -> some View {
        switch state {
        case .pending: Image(systemName: "circle").foregroundStyle(.tertiary)
        case .running: ProgressView().controlSize(.small)
        case .done: Image(systemName: "checkmark.circle.fill").foregroundStyle(.green)
        case .failed: Image(systemName: "exclamationmark.circle.fill").foregroundStyle(WgInk.warn)
        case .skipped: Image(systemName: "minus.circle").foregroundStyle(.tertiary)
        }
    }

    private func prefill() {
        guard host.isEmpty else { return }
        if let router = MihomoBackendStore.shared.remote {
            host = router.effectiveSSHHost
            port = router.sshPort
            user = router.sshUser
            keyPath = router.sshKeyPath
        } else if let gateway = RouterSetupSheet.defaultGateway() {
            host = gateway
        }
    }

    /// 默认网关通常就是路由器。
    static func defaultGateway() -> String? {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/sbin/route")
        process.arguments = ["-n", "get", "default"]
        let pipe = Pipe()
        process.standardOutput = pipe
        process.standardError = FileHandle.nullDevice
        guard (try? process.run()) != nil else { return nil }
        process.waitUntilExit()
        let text = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        for line in text.split(separator: "\n") {
            let parts = line.split(separator: ":", maxSplits: 1).map { $0.trimmingCharacters(in: .whitespaces) }
            if parts.count == 2, parts[0] == "gateway", !parts[1].isEmpty { return parts[1] }
        }
        return nil
    }

    private func set(_ index: Int, _ state: Step.State, _ detail: String = "") {
        steps[index].state = state
        steps[index].detail = detail
    }

    private func connect() async {
        running = true
        defer { running = false }
        steps = Step.initial
        let host = host.trimmingCharacters(in: .whitespaces)
        let user = user.trimmingCharacters(in: .whitespaces).isEmpty ? "root" : user.trimmingCharacters(in: .whitespaces)

        // 1. SSH（需要时先用密码装钥匙）
        set(0, .running)
        if needsPassword && !password.isEmpty {
            do {
                keyPath = try await RouterSSHSetup.install(host: host, port: port, user: user, password: password, preferredKey: keyPath)
                password = ""
                needsPassword = false
            } catch {
                set(0, .failed, error.localizedDescription)
                return
            }
        }
        let ssh = OpenWrtSSH(host: host, port: port, user: user, keyPath: keyPath)

        // 2. 探测（同时验证 SSH 免密可用）
        let probe: MihomoSync.Probe
        do {
            probe = try await MihomoSync.probe(ssh)
            set(0, .done, "\(user)@\(host):\(port)")
            set(1, .done, "\(Self.pluginTitle(probe.plugin)) · \(probe.config)")
        } catch let error as OpenWrtSSH.Failure where error.kind == .auth {
            needsPassword = true
            set(0, .failed, String(localized: "路由器不接受本机的钥匙。在上面输入一次路由器密码，Xtrim 会装上钥匙，以后免密登录。", bundle: .wgLocalized))
            return
        } catch let error as OpenWrtSSH.Failure {
            set(0, .failed, error.localizedDescription)
            return
        } catch {
            set(0, .done, "\(user)@\(host):\(port)")
            set(1, .failed, error.localizedDescription)
            return
        }

        // 3. 控制器：地址取路由器 IP + 配置里的端口，密钥取配置里的 secret
        set(2, .running)
        let controller = probe.controllerURL(routerHost: host)
        MihomoBackendStore.shared.upsertRouter(
            controller: controller ?? "http://\(host):9090", secret: probe.secret,
            label: Self.pluginTitle(probe.plugin), sshHost: host, sshPort: port, sshUser: user,
            sshKeyPath: keyPath, plugin: probe.plugin == "mihomo" ? "auto" : probe.plugin)
        if let controller {
            var detail = controller + (probe.secret.isEmpty ? "" : String(localized: " · 已读取密钥", bundle: .wgLocalized))
            if client.proxyServiceRunning {
                let settings = client.proxySettings
                let ok = await client.saveProxySettings(
                    address: controller, secret: probe.secret,
                    latencyTestURL: settings?.latencyTestURL ?? "https://www.gstatic.com/generate_204",
                    latencyTimeout: settings?.latencyTimeout ?? 5000,
                    latencyLow: settings?.latencyLow ?? 200, latencyMedium: settings?.latencyMedium ?? 500)
                if !ok {
                    detail += String(localized: "（控制器暂时连不上：路由器上的 external-controller 可能只监听 127.0.0.1）", bundle: .wgLocalized)
                }
            }
            set(2, .done, detail)
        } else {
            set(2, .done, String(localized: "配置里没有 external-controller：同步照常，「面板」连不上路由器", bundle: .wgLocalized))
        }

        // 4. 同步
        set(3, .running, String(localized: "首次同步会带上 GEO 库（约 13 MB）", bundle: .wgLocalized))
        do {
            _ = try await MihomoSync.run(client: client, includeGeo: client.mihomo?.geo_ready != true)
            set(3, .done)
        } catch {
            set(3, .failed, error.localizedDescription)
            set(4, .skipped)
            return
        }

        // 5. 切出口
        if switchAfter && client.exitAvailable(.mihomo) && client.currentExit != .mihomo {
            set(4, .running)
            await client.setExit(.mihomo)
            if client.currentExit == .mihomo {
                set(4, .done)
            } else {
                set(4, .failed, client.alertMsg ?? String(localized: "没有切过去", bundle: .wgLocalized))
                client.alertMsg = nil
            }
        } else {
            set(4, .skipped, client.currentExit == .mihomo ? String(localized: "已经是 mihomo 出口", bundle: .wgLocalized) : String(localized: "之后可在 VPN 页切换", bundle: .wgLocalized))
        }
        finished = true
        UserDefaults.standard.set(true, forKey: OnboardingSheet.doneKey)
    }

    static func pluginTitle(_ plugin: String) -> String {
        switch plugin {
        case "openclash": return "OpenClash"
        case "nikki": return "Nikki"
        default: return "mihomo"
        }
    }
}

/// SSH 钥匙选择：留空 = 用 ssh 默认钥匙与 ~/.ssh/config。
struct RouterKeyPicker: View {
    @Binding var keyPath: String

    var body: some View {
        HStack(spacing: WgSpace.s) {
            TextField("默认（~/.ssh 里的钥匙）", text: $keyPath)
                .textFieldStyle(.roundedBorder)
            Button("选择…") { choose() }
            if !keyPath.isEmpty {
                Button { keyPath = "" } label: { Image(systemName: "xmark.circle.fill") }
                    .buttonStyle(.plain)
                    .foregroundStyle(.secondary)
                    .help("改回默认钥匙")
            }
        }
    }

    private func choose() {
        let panel = NSOpenPanel()
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        panel.showsHiddenFiles = true
        panel.directoryURL = URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent(".ssh")
        panel.message = String(localized: "选择 SSH 私钥（不是 .pub）", bundle: .wgLocalized)
        if panel.runModal() == .OK, let url = panel.url {
            keyPath = url.path.replacingOccurrences(of: NSHomeDirectory(), with: "~")
        }
    }
}

// MARK: - 「面板 → 设置」里的路由器分区

struct RouterSettingsSection: View {
    @EnvironmentObject private var client: DaemonClient
    @ObservedObject private var store = MihomoBackendStore.shared
    @State private var host = ""
    @State private var port = 22
    @State private var user = "root"
    @State private var keyPath = ""
    @State private var plugin = "auto"
    @State private var password = ""
    @State private var testing = false
    @State private var result: (ok: Bool, text: String)?
    @State private var showPassword = false

    var body: some View {
        ProxySectionBlock(title: "路由器", icon: "wifi.router") {
            if let router = store.remote {
                VStack(spacing: WgSpace.m) {
                    ProxySettingRow(label: "控制器") {
                        Text(verbatim: router.baseURL?.absoluteString ?? "—")
                            .font(.callout.monospaced())
                            .textSelection(.enabled)
                    }
                    ProxySettingRow(label: "SSH 主机") {
                        HStack {
                            TextField(router.host, text: $host).textFieldStyle(.roundedBorder)
                            Text("端口").foregroundStyle(.secondary)
                            TextField("22", value: $port, format: .number.grouping(.never))
                                .textFieldStyle(.roundedBorder).frame(width: 70)
                        }
                    }
                    ProxySettingRow(label: "SSH 用户") {
                        TextField("root", text: $user).textFieldStyle(.roundedBorder).frame(width: 160)
                    }
                    ProxySettingRow(label: "SSH 钥匙") { RouterKeyPicker(keyPath: $keyPath) }
                    ProxySettingRow(label: "插件") {
                        Picker("插件", selection: $plugin) {
                            Text("自动识别").tag("auto")
                            Text(verbatim: "OpenClash").tag("openclash")
                            Text(verbatim: "Nikki").tag("nikki")
                        }
                        .labelsHidden()
                        .frame(width: 160)
                    }
                    if showPassword {
                        ProxySettingRow(label: "路由器密码") {
                            SecureField("只用这一次，用来装上本机钥匙", text: $password)
                                .textFieldStyle(.roundedBorder)
                        }
                    }
                    HStack(spacing: WgSpace.s) {
                        if let result {
                            Image(systemName: result.ok ? "checkmark.circle.fill" : "exclamationmark.circle.fill")
                                .foregroundStyle(result.ok ? .green : WgInk.warn)
                            Text(verbatim: result.text)
                                .font(.caption)
                                .foregroundStyle(.secondary)
                                .fixedSize(horizontal: false, vertical: true)
                                .textSelection(.enabled)
                        }
                        Spacer()
                        Button("重新连接…") { client.showRouterSetup = true }
                        Button(showPassword ? "装上钥匙" : "设置免密登录") {
                            if showPassword { Task { await installKey() } } else { showPassword = true }
                        }
                        .disabled(testing || (showPassword && password.isEmpty))
                        Button(testing ? "正在测试" : "保存并测试") { Task { await saveAndTest() } }
                            .buttonStyle(WgCapsuleButtonStyle(tint: WgInk.signal))
                            .disabled(testing)
                    }
                }
                .task(id: router.id) { load(router) }
            } else {
                HStack(spacing: WgSpace.m) {
                    Text("还没有设置路由器。同步 mihomo 配置、切到 mihomo 出口都需要它。")
                        .font(.callout)
                        .foregroundStyle(.secondary)
                    Spacer()
                    Button("连接路由器…") { client.showRouterSetup = true }
                        .buttonStyle(WgCapsuleButtonStyle(tint: WgInk.signal))
                }
            }
        }
    }

    private func load(_ router: MihomoBackend) {
        host = router.effectiveSSHHost
        port = router.sshPort
        user = router.sshUser
        keyPath = router.sshKeyPath
        plugin = router.rulePlugin
    }

    private func save() {
        store.updateRouterSSH(host: host.trimmingCharacters(in: .whitespaces), port: port,
                              user: user.trimmingCharacters(in: .whitespaces), keyPath: keyPath, plugin: plugin)
    }

    private func saveAndTest() async {
        save()
        guard let router = store.remote else { return }
        testing = true
        defer { testing = false }
        do {
            let probe = try await MihomoSync.probe(OpenWrtSSH(backend: router))
            result = (true, String(localized: "SSH 可用 · \(RouterSetupSheet.pluginTitle(probe.plugin)) · \(probe.config)", bundle: .wgLocalized))
        } catch let error as OpenWrtSSH.Failure where error.kind == .auth {
            showPassword = true
            result = (false, error.localizedDescription)
        } catch {
            result = (false, error.localizedDescription)
        }
    }

    private func installKey() async {
        save()
        testing = true
        defer { testing = false }
        do {
            let installed = try await RouterSSHSetup.install(host: host, port: port, user: user.isEmpty ? "root" : user,
                                                             password: password, preferredKey: keyPath)
            password = ""
            showPassword = false
            keyPath = installed
            save()
            result = (true, String(localized: "已装上钥匙 \(installed)，以后免密登录", bundle: .wgLocalized))
        } catch {
            result = (false, error.localizedDescription)
        }
    }
}

// MARK: - 首次使用引导

struct OnboardingSheet: View {
    @EnvironmentObject private var client: DaemonClient
    @Environment(\.dismiss) private var dismiss
    static let doneKey = "onboarding.done"

    /// 第一次打开、什么都没配置过时才出现。
    @MainActor
    static func shouldShow(_ client: DaemonClient) -> Bool {
        guard !UserDefaults.standard.bool(forKey: doneKey) else { return false }
        let onlyDefault = client.profiles.isEmpty || client.profiles == ["default"]
        return onlyDefault && client.activeProfileName == nil && MihomoBackendStore.shared.remote == nil
    }

    var body: some View {
        VStack(alignment: .leading, spacing: WgSpace.l) {
            VStack(alignment: .leading, spacing: WgSpace.xs) {
                Text("开始使用 Xtrim").font(.title2.weight(.semibold))
                Text("先选你要怎么连回家（或连到服务器）。之后随时可以再加另一种。")
                    .font(.callout).foregroundStyle(.secondary)
            }
            choice(symbol: "doc.badge.plus", title: "我有 WireGuard 配置文件",
                   detail: "导入路由器或服务器给的 .conf 文件。在外自动连上，回到受信任的网络自动断开。") {
                finish()
                client.pageRequest = .profile
                client.profileImportRequest = true
            }
            choice(symbol: "wifi.router", title: "连接路由器上的 mihomo",
                   detail: "路由器装了 OpenClash / Nikki / mihomo：填一次路由器地址，自动同步它的规则和节点到本机。") {
                finish()
                client.showRouterSetup = true
            }
            HStack {
                Spacer()
                Button("以后再说") { finish() }
                    .keyboardShortcut(.cancelAction)
            }
        }
        .wgPadding(.xl)
        .frame(width: 500)
    }

    private func choice(symbol: String, title: LocalizedStringKey, detail: LocalizedStringKey,
                        action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(alignment: .top, spacing: WgSpace.m) {
                Image(systemName: symbol)
                    .font(.system(size: WgType.large))
                    .frame(width: 32)
                    .foregroundStyle(WgInk.ink)
                VStack(alignment: .leading, spacing: WgSpace.xs) {
                    Text(title).font(.headline)
                    Text(detail).font(.callout).foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 0)
                Image(systemName: "chevron.right").foregroundStyle(.tertiary)
            }
            .wgPadding(.m)
            .frame(maxWidth: .infinity, alignment: .leading)
            .contentShape(Rectangle())
            .wgInteractiveSurface(cornerRadius: WgDesign.cardRadius)
        }
        .buttonStyle(.plain)
    }

    private func finish() {
        UserDefaults.standard.set(true, forKey: Self.doneKey)
        dismiss()
        client.showOnboarding = false
    }
}
