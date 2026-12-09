import AppKit
import SwiftUI
import UserNotifications

/// 版本更新提示：定期查 GitHub 上的最新正式版，比当前新就提示（每个版本只通知一次）。
///
/// 只提示、不自动安装：App 是临时签名，替换后要用户自己确认；「下载」直接拿 Release 里的 DMG。
/// 版本号是单个递增整数（v47 = 47），比较只看数字。查不到（断网、GitHub 被墙）就安静地等下一轮。
@MainActor
final class WgUpdateChecker: ObservableObject {
    static let shared = WgUpdateChecker()

    static let repo = "Zichao-xu/Xtrim"
    private static let autoKey = "update.autoCheck"
    private static let notifiedKey = "update.notifiedVersion"
    private static let skippedKey = "update.skippedVersion"
    private static let lastCheckKey = "update.lastCheck"
    private static let interval: TimeInterval = 12 * 3600

    struct Release: Equatable {
        var version: Int
        var tag: String
        var notes: String
        var page: URL
        var dmg: URL?
    }

    @Published private(set) var latest: Release?
    @Published private(set) var checking = false
    @Published private(set) var lastError: String?
    @Published var autoCheck: Bool = UserDefaults.standard.object(forKey: WgUpdateChecker.autoKey) as? Bool ?? true {
        didSet { UserDefaults.standard.set(autoCheck, forKey: Self.autoKey) }
    }

    var currentVersion: Int {
        Int(Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "") ?? 0
    }

    /// 有比当前新、且没被跳过的版本。
    var available: Release? {
        guard let latest, latest.version > currentVersion else { return nil }
        if UserDefaults.standard.integer(forKey: Self.skippedKey) == latest.version { return nil }
        return latest
    }

    private var started = false

    /// 启动后稍等再查，之后每 12 小时一次；关掉自动检查则只在手动点时查。
    func startPeriodicCheck() async {
        guard !started else { return }
        started = true
        try? await Task.sleep(for: .seconds(20))
        while !Task.isCancelled {
            let last = UserDefaults.standard.double(forKey: Self.lastCheckKey)
            if autoCheck && Date().timeIntervalSince1970 - last >= Self.interval {
                await check(userInitiated: false)
            }
            try? await Task.sleep(for: .seconds(3600))
        }
    }

    func check(userInitiated: Bool) async {
        guard !checking else { return }
        checking = true
        defer { checking = false }
        do {
            let release = try await fetchLatest()
            latest = release
            lastError = nil
            UserDefaults.standard.set(Date().timeIntervalSince1970, forKey: Self.lastCheckKey)
            if userInitiated && release.version > currentVersion {
                // 手动检查：之前跳过的版本也重新显示
                UserDefaults.standard.removeObject(forKey: Self.skippedKey)
                objectWillChange.send()
            }
            notifyIfNeeded()
        } catch {
            lastError = userInitiated ? error.localizedDescription : nil
        }
    }

    func skip(_ release: Release) {
        UserDefaults.standard.set(release.version, forKey: Self.skippedKey)
        objectWillChange.send()
    }

    func download(_ release: Release) {
        NSWorkspace.shared.open(release.dmg ?? release.page)
    }

    private func notifyIfNeeded() {
        guard let release = available,
              UserDefaults.standard.integer(forKey: Self.notifiedKey) < release.version else { return }
        UserDefaults.standard.set(release.version, forKey: Self.notifiedKey)
        let title = String(localized: "Xtrim \(release.tag) 可以更新了", bundle: .wgLocalized)
        let detail = String(localized: "当前是 v\(currentVersion)。到「关于」查看更新内容并下载。", bundle: .wgLocalized)
        WgSenseApp.sharedClient.showInAppToast(title: title, detail: detail, symbol: "arrow.down.circle")
        let content = UNMutableNotificationContent()
        content.title = title
        content.body = detail
        content.categoryIdentifier = "wgsense.update"
        UNUserNotificationCenter.current().add(
            UNNotificationRequest(identifier: "wgsense.update.\(release.version)", content: content, trigger: nil))
    }

    struct Failure: LocalizedError {
        var message: String
        var errorDescription: String? { message }
    }

    /// GitHub API；接口不通时退回读 /releases/latest 的跳转地址拿版本号（github.com 往往比 api 子域好连）。
    private func fetchLatest() async throws -> Release {
        do {
            return try await fetchFromAPI()
        } catch {
            if let release = try? await fetchFromRedirect() { return release }
            throw Failure(message: String(localized: "连不上 GitHub，稍后再试：\(error.localizedDescription)", bundle: .wgLocalized))
        }
    }

    private func fetchFromAPI() async throws -> Release {
        var req = URLRequest(url: URL(string: "https://api.github.com/repos/\(Self.repo)/releases/latest")!, timeoutInterval: 15)
        req.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        let (data, resp) = try await URLSession.shared.data(for: req)
        guard (resp as? HTTPURLResponse)?.statusCode == 200 else {
            throw Failure(message: "HTTP \((resp as? HTTPURLResponse)?.statusCode ?? 0)")
        }
        struct Payload: Decodable {
            struct Asset: Decodable { var name: String; var browser_download_url: URL }
            var tag_name: String
            var body: String?
            var html_url: URL
            var prerelease: Bool
            var assets: [Asset]
        }
        let p = try JSONDecoder().decode(Payload.self, from: data)
        guard let version = Self.versionNumber(p.tag_name) else { throw Failure(message: p.tag_name) }
        let dmg = p.assets.first { $0.name.hasSuffix(".dmg") }?.browser_download_url
        return Release(version: version, tag: p.tag_name, notes: p.body ?? "", page: p.html_url, dmg: dmg)
    }

    private func fetchFromRedirect() async throws -> Release {
        let url = URL(string: "https://github.com/\(Self.repo)/releases/latest")!
        var req = URLRequest(url: url, timeoutInterval: 15)
        req.httpMethod = "HEAD"
        let (_, resp) = try await URLSession.shared.data(for: req)
        guard let final = resp.url, let version = Self.versionNumber(final.lastPathComponent) else {
            throw Failure(message: "no tag")
        }
        let tag = final.lastPathComponent
        let dmg = URL(string: "https://github.com/\(Self.repo)/releases/download/\(tag)/Xtrim-macOS.dmg")
        return Release(version: version, tag: tag, notes: "", page: final, dmg: dmg)
    }

    /// "v48" → 48；带 - 的预发布标签不算。
    static func versionNumber(_ tag: String) -> Int? {
        guard !tag.contains("-") else { return nil }
        return Int(tag.hasPrefix("v") ? String(tag.dropFirst()) : tag)
    }
}

/// 「关于」页里的更新分区。
struct WgUpdateSection: View {
    @ObservedObject private var updater = WgUpdateChecker.shared
    @State private var showNotes = false

    var body: some View {
        WgSection(title: "更新") {
            WgRow(symbol: "arrow.down.circle.fill", tint: updater.available != nil ? .blue : .gray, title: "版本") {
                HStack(spacing: WgSpace.s) {
                    if let release = updater.available {
                        WgValue(String(localized: "\(release.tag) 可以更新", bundle: .wgLocalized))
                        if !release.notes.isEmpty {
                            Button("更新内容") { showNotes = true }.buttonStyle(WgPillButtonStyle())
                        }
                        Button("下载") { updater.download(release) }
                            .buttonStyle(WgPillButtonStyle(tint: WgInk.signal))
                        Button("跳过此版本") { updater.skip(release) }.buttonStyle(WgPillButtonStyle())
                    } else if let error = updater.lastError {
                        Text(verbatim: error).font(.caption).foregroundStyle(WgInk.warn).lineLimit(2)
                    } else if updater.latest != nil {
                        WgValue(String(localized: "已是最新", bundle: .wgLocalized))
                    }
                    Button(updater.checking ? "正在检查" : "检查更新") {
                        Task { await updater.check(userInitiated: true) }
                    }
                    .buttonStyle(WgPillButtonStyle())
                    .disabled(updater.checking)
                }
            }
            WgRowDivider()
            WgRow(symbol: "clock.arrow.circlepath", tint: .gray, title: "自动检查更新") {
                Toggle("", isOn: $updater.autoCheck).toggleStyle(.switch).controlSize(.small).labelsHidden()
            }
        }
        .sheet(isPresented: $showNotes) {
            if let release = updater.available {
                VStack(alignment: .leading, spacing: WgSpace.m) {
                    Text(verbatim: "Xtrim \(release.tag)").font(.title2.weight(.semibold))
                    ScrollView {
                        Text((try? AttributedString(markdown: release.notes,
                                                    options: .init(interpretedSyntax: .inlineOnlyPreservingWhitespace)))
                             ?? AttributedString(release.notes))
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .textSelection(.enabled)
                    }
                    HStack {
                        Button("在 GitHub 上查看") { NSWorkspace.shared.open(release.page) }
                        Spacer()
                        Button("关闭") { showNotes = false }.keyboardShortcut(.cancelAction)
                        Button("下载") { updater.download(release); showNotes = false }
                            .buttonStyle(WgCapsuleButtonStyle(tint: WgInk.signal))
                            .keyboardShortcut(.defaultAction)
                    }
                }
                .wgPadding(.xl)
                .frame(width: 560, height: 480)
            }
        }
    }
}

/// 「关于」页里的命令行工具分区：xtrim 随 App 分发，装到 /usr/local/bin 即可在终端里用。
struct WgCLISection: View {
    @State private var message: String?

    private var bundled: String {
        Bundle.main.resourceURL?.appendingPathComponent("bin/xtrim").path ?? "/Applications/Xtrim.app/Contents/Resources/bin/xtrim"
    }
    private let target = "/usr/local/bin/xtrim"

    private var installed: Bool {
        (try? FileManager.default.destinationOfSymbolicLink(atPath: target)) == bundled
    }

    var body: some View {
        WgSection(title: "命令行") {
            WgRow(symbol: "terminal.fill", tint: .gray, title: "xtrim") {
                HStack(spacing: WgSpace.s) {
                    if let message {
                        Text(verbatim: message).font(.caption).foregroundStyle(.secondary).lineLimit(2)
                    } else {
                        WgValue(installed ? target : String(localized: "未安装", bundle: .wgLocalized))
                    }
                    Button(installed ? "重新安装" : "安装") { install() }
                        .buttonStyle(WgPillButtonStyle())
                        .help("在 /usr/local/bin 建一个指向 App 内 xtrim 的链接（需要管理员密码）")
                }
            }
        }
    }

    private func install() {
        let script = "mkdir -p /usr/local/bin && ln -sf '\(bundled)' '\(target)'"
        let apple = "do shell script \"\(script)\" with administrator privileges"
        var error: NSDictionary?
        NSAppleScript(source: apple)?.executeAndReturnError(&error)
        if error == nil {
            message = String(localized: "已安装：在终端运行 xtrim help", bundle: .wgLocalized)
        } else {
            message = String(localized: "没有安装（已取消或失败）", bundle: .wgLocalized)
        }
    }
}
