import Foundation

/// 从路由器（「面板」里配置的路由器后端）同步 mihomo 配置给本机内置内核。
///
/// App 以登录用户身份用 SSH 在路由器上跑 App 自带的 router-sync.sh（与命令行工具 xtrim 共用）：
/// 先探测内核实际用的目录与配置（OpenClash / Nikki / 原生 mihomo 都认），再把需要的文件打包落到本机缓存，
/// 交给网络服务：网络服务只收白名单里的文件，把路由器专用的部分改写成 Mac 版，内核校验通过才替换。
/// SSH 私钥等敏感文件不打包。GEO 数据库只在第一次同步时带上（体积大、很少变）。
enum MihomoSync {
    struct Failure: LocalizedError {
        var message: String
        var errorDescription: String? { message }
    }

    /// 路由器上探测到的内核：目录、实际配置、插件类型、控制器地址与密钥（来自配置本身）。
    struct Probe: Equatable {
        var dir: String
        var config: String
        var plugin: String
        var controller: String
        var secret: String

        /// 控制器在 Mac 上的访问地址：配置里常写 0.0.0.0:9090 / :9090，主机换成路由器地址。
        func controllerURL(routerHost: String) -> String? {
            guard !controller.isEmpty else { return nil }
            var text = controller
            if let range = text.range(of: "://") { text = String(text[range.upperBound...]) }
            let port = text.split(separator: ":").last.map(String.init) ?? ""
            guard Int(port) != nil else { return nil }
            let host = routerHost.contains(":") ? "[\(routerHost)]" : routerHost
            return "http://\(host):\(port)"
        }
    }

    /// App 自带的路由器端脚本。
    static func script() throws -> String {
        guard let url = Bundle.main.url(forResource: "router-sync", withExtension: "sh", subdirectory: "packaging"),
              let text = try? String(contentsOf: url, encoding: .utf8) else {
            throw Failure(message: String(localized: "App 里缺少 router-sync.sh，请重新安装 Xtrim", bundle: .wgLocalized))
        }
        return text
    }

    static func probe(_ ssh: OpenWrtSSH) async throws -> Probe {
        let data: Data
        do {
            data = try await ssh.run(try script(), arguments: ["probe"], timeout: 30)
        } catch let error as OpenWrtSSH.Failure where error.exitCode == 3 {
            throw Failure(message: String(localized: "路由器上没有找到 mihomo：既没有运行中的内核，也没有 /etc/mihomo、/etc/nikki、/etc/openclash 下的配置", bundle: .wgLocalized))
        }
        var values: [String: String] = [:]
        for line in String(decoding: data, as: UTF8.self).split(separator: "\n") {
            guard let eq = line.firstIndex(of: "=") else { continue }
            values[String(line[..<eq])] = String(line[line.index(after: eq)...])
        }
        guard let dir = values["dir"], !dir.isEmpty else {
            throw Failure(message: String(localized: "路由器上没有找到 mihomo 的配置目录", bundle: .wgLocalized))
        }
        return Probe(dir: dir, config: values["config"] ?? "\(dir)/config.yaml", plugin: values["plugin"] ?? "mihomo",
                     controller: values["controller"] ?? "", secret: values["secret"] ?? "")
    }

    /// 打包并导入；返回导入后的内核状态。
    @MainActor
    static func run(client: DaemonClient, includeGeo: Bool) async throws -> MihomoStatus {
        let fetched = try await fetch(includeGeo: includeGeo)
        defer { try? FileManager.default.removeItem(at: fetched.bundle) }
        return try await client.importMihomo(bundle: fetched.bundle.path, origin: fetched.origin,
                                             selections: fetched.selections)
    }

    /// 路由器内核里各手选组当前选中的节点（组名 → 节点名）。
    /// 这些选择只存在路由器的运行时缓存里，不在 yaml 中；不带过来，本机内核就会按 yaml 里的第一项选。
    @MainActor
    static func selections(from backend: MihomoBackend) async -> [String: String] {
        guard let base = backend.baseURL?.appendingPathComponent("proxies") else { return [:] }
        var req = URLRequest(url: base, timeoutInterval: 8)
        let secret = MihomoBackendStore.shared.secret(for: backend)
        if !secret.isEmpty { req.setValue("Bearer \(secret)", forHTTPHeaderField: "Authorization") }
        guard let (data, resp) = try? await URLSession.shared.data(for: req),
              (resp as? HTTPURLResponse)?.statusCode == 200,
              let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let proxies = json["proxies"] as? [String: [String: Any]] else { return [:] }
        var out: [String: String] = [:]
        for (name, p) in proxies where (p["type"] as? String) == "Selector" {
            if let now = p["now"] as? String, !now.isEmpty { out[name] = now }
        }
        return out
    }

    /// 只拉取打包到本机缓存，不导入（切换出口时要先趁隧道还连着把配置拿到手）。
    @MainActor
    static func fetch(includeGeo: Bool) async throws -> (bundle: URL, origin: String, selections: [String: String]) {
        guard let backend = MihomoBackendStore.shared.remote else {
            throw Failure(message: String(localized: "还没有设置路由器：先连接路由器，才知道从哪里同步 mihomo 配置", bundle: .wgLocalized))
        }
        let ssh = OpenWrtSSH(backend: backend)
        let found = try await probe(ssh)
        let data: Data
        do {
            data = try await ssh.run(try script(), arguments: ["fetch", found.dir, found.config, includeGeo ? "1" : "0"], timeout: 120)
        } catch let error as OpenWrtSSH.Failure {
            throw Failure(message: String(localized: "从 \(backend.effectiveSSHHost) 拉取配置失败：\(error.message)", bundle: .wgLocalized))
        }
        guard data.count > 64 else {
            throw Failure(message: String(localized: "路由器上没有 \(found.config)", bundle: .wgLocalized))
        }
        let cache = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("WgSense", isDirectory: true)
        try FileManager.default.createDirectory(at: cache, withIntermediateDirectories: true)
        let bundle = cache.appendingPathComponent("router-mihomo.tgz")
        try data.write(to: bundle, options: .atomic)
        let selections = await selections(from: backend)
        return (bundle, "\(backend.sshUser)@\(backend.effectiveSSHHost):\(found.dir)", selections)
    }
}

/// SSH 免密登录：本机没有可用钥匙就生成一把 Xtrim 专用的，用路由器密码登录一次把公钥装上。
/// 密码只经环境变量交给这一次 ssh 的 askpass 小脚本，不落盘、不进日志。
enum RouterSSHSetup {
    static let dedicatedKey = "~/.ssh/xtrim_router_ed25519"

    struct Failure: LocalizedError {
        var message: String
        var errorDescription: String? { message }
    }

    /// 返回装上的私钥路径（写回路由器设置）。
    static func install(host: String, port: Int, user: String, password: String, preferredKey: String) async throws -> String {
        let keyPath = try ensureKey(preferredKey)
        let pubPath = (keyPath as NSString).expandingTildeInPath + ".pub"
        guard let pub = try? String(contentsOfFile: pubPath, encoding: .utf8).trimmingCharacters(in: .whitespacesAndNewlines),
              !pub.isEmpty else {
            throw Failure(message: String(localized: "读不到公钥 \(pubPath)", bundle: .wgLocalized))
        }
        let askpass = FileManager.default.temporaryDirectory.appendingPathComponent("xtrim-askpass-\(UUID().uuidString).sh")
        try "#!/bin/sh\nprintf '%s\\n' \"$XTRIM_SSH_PASSWORD\"\n".write(to: askpass, atomically: true, encoding: .utf8)
        try FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: askpass.path)
        defer { try? FileManager.default.removeItem(at: askpass) }

        let ssh = OpenWrtSSH(host: host, port: port, user: user)
        let env = [
            "SSH_ASKPASS": askpass.path, "SSH_ASKPASS_REQUIRE": "force", "DISPLAY": ":0",
            "XTRIM_SSH_PASSWORD": password,
        ]
        do {
            _ = try await ssh.run(try MihomoSync.script(), arguments: ["authorize", pub], timeout: 30,
                                  environment: env, batch: false,
                                  extraOptions: ["-o", "PubkeyAuthentication=no",
                                                 "-o", "PreferredAuthentications=password,keyboard-interactive",
                                                 "-o", "NumberOfPasswordPrompts=1"])
        } catch let error as OpenWrtSSH.Failure where error.kind == .auth {
            throw Failure(message: String(localized: "路由器密码不对，或路由器不允许 \(user) 用密码登录", bundle: .wgLocalized))
        }
        // 装好后用钥匙再登一次确认
        let check = OpenWrtSSH(host: host, port: port, user: user, keyPath: keyPath)
        _ = try await check.run("true", timeout: 15)
        return keyPath
    }

    /// 选一把钥匙：设置里指定的 → ~/.ssh/id_ed25519 → ~/.ssh/id_rsa → 生成 Xtrim 专用的。
    static func ensureKey(_ preferred: String) throws -> String {
        let fm = FileManager.default
        for candidate in [preferred, "~/.ssh/id_ed25519", "~/.ssh/id_rsa", dedicatedKey] where !candidate.isEmpty {
            let path = (candidate as NSString).expandingTildeInPath
            if fm.fileExists(atPath: path), fm.fileExists(atPath: path + ".pub") { return candidate }
        }
        let path = (dedicatedKey as NSString).expandingTildeInPath
        try fm.createDirectory(atPath: (path as NSString).deletingLastPathComponent, withIntermediateDirectories: true,
                               attributes: [.posixPermissions: 0o700])
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/ssh-keygen")
        process.arguments = ["-q", "-t", "ed25519", "-N", "", "-C", "xtrim", "-f", path]
        process.standardOutput = FileHandle.nullDevice
        process.standardError = FileHandle.nullDevice
        try process.run()
        process.waitUntilExit()
        guard process.terminationStatus == 0 else {
            throw Failure(message: String(localized: "生成 SSH 钥匙失败", bundle: .wgLocalized))
        }
        return dedicatedKey
    }
}
