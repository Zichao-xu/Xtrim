import SwiftUI
import UniformTypeIdentifiers

// MARK: - Profile 管理入口

struct ProfileManagerView: View {
    @EnvironmentObject var client: DaemonClient
    @State private var showImport = false
    @State private var showExport = false
    @State private var exportProfile: String?
    @State private var showDeleteConfirm = false
    @State private var deleteProfile: String?
    @State private var editProfile: ProfileName?

// Wrapper for sheet(item:)
struct ProfileName: Identifiable {
    let name: String
    var id: String { name }
}

    var body: some View {
        WgPage(title: "配置", subtitle: "AXIS", word: "PROFILES") {
            HStack(spacing: WgSpace.s) {
                Button { showImport = true } label: { Label("导入", systemImage: "square.and.arrow.down") }
                    .buttonStyle(WgPillButtonStyle())
            }
        } content: {
            if client.profiles.isEmpty {
                emptyState
            } else {
                WgSection(title: nil) {
                    ForEach(client.profiles, id: \.self) { p in
                        profileRow(p)
                        if p != client.profiles.last { WgRowDivider() }
                    }
                }
            }
        }
        .onAppear { if client.profileImportRequest { showImport = true; client.profileImportRequest = false } }
        .onChange(of: client.profileImportRequest) { _, requested in
            if requested { showImport = true; client.profileImportRequest = false }
        }
        .sheet(isPresented: $showImport) {
            ImportConfView(heading: "导入 AXIS 配置",
                           panelTitle: String(localized: "选择配置文件", bundle: .wgLocalized)) { name, content in
                Task {
                    await client.importProfile(name: name, content: content)
                    await client.fetchProfiles()
                    showImport = false
                }
            }
        }
        .sheet(isPresented: $showExport) {
            if let name = exportProfile {
                ExportConfView(profileName: name) { success in
                    showExport = false
                }
                .environmentObject(client)
            }
        }
        .sheet(item: $editProfile) { item in
            EditProfileView(profileName: item.name) {
                Task {
                    await client.fetchProfiles()
                    // 如果编辑的是当前出口正在用的 profile，重新连接使其生效
                    let inUse = client.activeAXISProfile == item.name
                    if inUse && client.axis?.usingMesh != true && client.currentExit == .axis && client.isTunnelUp {
                        await client.post("disconnect")
                        await client.post("connect")
                    }
                }
                editProfile = nil
            }
            .environmentObject(client)
        }
        .confirmationDialog("确认删除？", isPresented: $showDeleteConfirm) {
            Button("删除 \(deleteProfile ?? "")", role: .destructive) {
                if let name = deleteProfile {
                    Task {
                        await client.deleteProfile(name: name)
                        await client.fetchProfiles()
                    }
                }
            }
            Button("取消", role: .cancel) {}
        }
        .task { await client.fetchProfiles() }
    }

    // MARK: - 空状态
    private var emptyState: some View {
        VStack(spacing: WgSpace.m) {
            WgSquareBadge(symbol: "doc.badge.plus", tint: .orange, size: 44)
            Text("还没有配置")
                .font(.system(size: WgType.title, weight: .semibold))
            Text("请在配置页导入已配对的 AXIS 配置")
                .font(.system(size: WgType.sub))
                .foregroundStyle(.secondary)
            Button { showImport = true } label: { Text("导入配置") }
                .buttonStyle(WgCapsuleButtonStyle(tint: WgInk.signal))
                .wgPadding(.top, .s)
        }
        .frame(maxWidth: .infinity)
        .wgPadding(.xl)
        .wgInteractiveSurface(cornerRadius: WgDesign.cardRadius)
    }

    private func profileRow(_ name: String) -> some View {
        let isActive = client.activeAXISProfile == name
        let kindLabel = Text(verbatim: "AXIS")
        return WgRow(
            symbol: "point.3.connected.trianglepath.dotted",
            tint: isActive ? .green : .gray,
            title: LocalizedStringKey(name),
            subtitle: isActive ? kindLabel + Text(verbatim: " · ") + Text("使用中")
                : kindLabel
        ) {
            HStack(spacing: WgSpace.zero) {
                if !isActive {
                    Button("切换") { Task { await client.switchProfile(name) } }
                        .buttonStyle(WgPillButtonStyle())
                        .wgPadding(.trailing, .s)
                }
                Button { editProfile = ProfileName(name: name) } label: { Image(systemName: "pencil") }
                    .buttonStyle(WgToolbarIconButtonStyle())
                    .help("编辑")
                Button {
                    exportProfile = name
                    showExport = true
                } label: { Image(systemName: "square.and.arrow.up") }
                    .buttonStyle(WgToolbarIconButtonStyle())
                    .help("导出 .conf")
                Button {
                    deleteProfile = name
                    showDeleteConfirm = true
                } label: { Image(systemName: "trash") }
                    .buttonStyle(WgToolbarIconButtonStyle())
                    .help("删除")
            }
        }
    }
}

// MARK: - 导入 .conf 文件

struct ImportConfView: View {
    @Environment(\.dismiss) private var dismiss
    @State private var fileName: String = ""
    @State private var fileContent: String = ""
    @State private var profileName: String = ""
    @State private var isDropTargeted = false
    @State private var error: String?
    /// AXIS 配置复用同一个导入框，只换标题。
    var heading: LocalizedStringKey = "导入 AXIS 配置"
    var panelTitle: String = String(localized: "选择 AXIS 配置文件", bundle: .wgLocalized)
    let onComplete: (String, String) -> Void

    var body: some View {
        VStack(spacing: WgSpace.m) {
            Text(heading).font(.title2).fontWeight(.semibold)

            // 拖拽区域
            VStack(spacing: WgSpace.s) {
                if fileContent.isEmpty {
                    Image(systemName: "doc.text.fill")
                        .font(.system(size: WgType.display))
                        .foregroundStyle(.tint)
                        .scaleEffect(isDropTargeted ? 1.15 : 1.0)
                        .animation(.spring(response: 0.3), value: isDropTargeted)

                    Text("拖拽 .conf 文件到此处")
                        .font(.headline)
                    Text("或点击下方按钮选择文件")
                        .font(.caption)
                        .foregroundStyle(.secondary)

                    Button("选择文件") { pickFile() }
                        .buttonStyle(.borderedProminent)
                } else {
                    // 已加载预览
                    Image(systemName: "checkmark.circle.fill")
                        .font(.system(size: WgType.display))
                        .foregroundStyle(.green)
                        .transition(.scale.combined(with: .opacity))

                    Text(fileName).font(.headline)
                    ScrollView {
                        Text(fileContent)
                            .font(.system(.caption, design: .monospaced))
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .textSelection(.enabled)
                    }
                    .frame(maxHeight: 150)
                    .wgPadding(.s)
                    .wgSettingsPanelSurface()

                    Button("重新选择") {
                        fileContent = ""
                        fileName = ""
                        profileName = ""
                    }
                    .buttonStyle(.bordered)
                }
            }
            .wgPadding(.xl)
            .frame(maxWidth: .infinity)
            .background(
                RoundedRectangle(cornerRadius: WgRadius.s)
                    .fill(isDropTargeted ? WgInk.signal.opacity(0.1) : Color.clear)
                    .overlay(
                        RoundedRectangle(cornerRadius: WgRadius.s)
                            .strokeBorder(
                                isDropTargeted ? WgInk.signal : Color.secondary.opacity(0.3),
                                style: StrokeStyle(lineWidth: 2, dash: [8])
                            )
                    )
            )
            .onDrop(of: [.fileURL], isTargeted: $isDropTargeted) { providers in
                handleDrop(providers)
                return true
            }

            // Profile 名称
            if !fileContent.isEmpty {
                VStack(alignment: .leading, spacing: WgSpace.s) {
                    Text("Profile 名称").font(.caption).foregroundStyle(.secondary)
                    TextField("如：home-vpn", text: $profileName)
                        .textFieldStyle(.roundedBorder)
                }
                .transition(.move(edge: .top).combined(with: .opacity))
            }

            if let error = error {
                Text(error).foregroundStyle(.red).font(.caption)
            }

            // 底部按钮
            HStack {
                Button("取消") { dismiss() }
                    .buttonStyle(.bordered)
                Spacer()
                Button("导入") {
                    let name = profileName.isEmpty ? fileName.replacingOccurrences(of: ".conf", with: "") : profileName
                    onComplete(name, fileContent)
                }
                .buttonStyle(.borderedProminent)
                .disabled(fileContent.isEmpty)
            }
        }
        .wgPadding(.m)
        .frame(width: 480, height: 560)
        .animation(.spring(response: 0.4, dampingFraction: 0.8), value: fileContent.isEmpty)
    }

    private func pickFile() {
        let panel = NSOpenPanel()
        panel.allowsMultipleSelection = false
        panel.canChooseDirectories = false
        panel.canChooseFiles = true
        panel.title = panelTitle
        panel.message = String(localized: "选择 .conf 文件", bundle: .wgLocalized)
        // 不限制文件类型，.conf 没有标准 UTType，用 allowedFileTypes 过滤扩展名
        panel.allowedFileTypes = ["conf", "txt"]
        if panel.runModal() == .OK, let url = panel.url {
            loadFile(url)
        }
    }

    private func handleDrop(_ providers: [NSItemProvider]) {
        for provider in providers {
            provider.loadItem(forTypeIdentifier: "public.file-url", options: nil) { item, _ in
                if let data = item as? Data, let url = URL(dataRepresentation: data, relativeTo: nil) {
                    DispatchQueue.main.async { loadFile(url) }
                }
            }
        }
    }

    private func loadFile(_ url: URL) {
        do {
            let content = try String(contentsOf: url, encoding: .utf8)
            fileContent = content
            fileName = url.lastPathComponent
            profileName = url.deletingPathExtension().lastPathComponent
            error = nil
        } catch {
            self.error = String(localized: "读取文件失败: \(error.localizedDescription)", bundle: .wgLocalized)
        }
    }
}

// MARK: - 导出 .conf 文件

struct ExportConfView: View {
    @EnvironmentObject var client: DaemonClient
    let profileName: String
    @State private var content: String = ""
    @State private var loaded = false
    @State private var done = false
    let onComplete: (Bool) -> Void

    var body: some View {
        VStack(spacing: WgSpace.m) {
            Text("导出 \(profileName)").font(.title2).fontWeight(.semibold)

            if !loaded {
                ProgressView("加载配置...")
            } else {
                Image(systemName: done ? "checkmark.circle.fill" : "doc.text.fill")
                    .font(.system(size: WgType.display))
                    .foregroundStyle(done ? Color.green : WgInk.signal)
                    .transition(.scale.combined(with: .opacity))

                Text(done ? "已保存到文件" : "配置内容预览").font(.headline)

                if !done {
                    ScrollView {
                        Text(content)
                            .font(.system(.caption, design: .monospaced))
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .textSelection(.enabled)
                    }
                    .frame(maxHeight: 200)
                    .wgPadding(.s)
                    .wgSettingsPanelSurface()

                    Button("保存到文件") { saveFile() }
                        .buttonStyle(.borderedProminent)
                }
            }

            Spacer()
            Button(done ? "完成" : "关闭") { onComplete(done) }
                .buttonStyle(.bordered)
        }
        .wgPadding(.m)
        .frame(width: 440, height: 420)
        .task {
            let result = await client.exportProfile(name: profileName)
            content = result
            loaded = true
        }
        .animation(.spring(response: 0.4), value: done)
    }

    private func saveFile() {
        let panel = NSSavePanel()
        panel.nameFieldStringValue = "\(profileName).conf"
        panel.allowedContentTypes = [.plainText]
        if panel.runModal() == .OK, let url = panel.url {
            try? content.write(to: url, atomically: true, encoding: .utf8)
            done = true
        }
    }
}

// MARK: - 编辑 Profile

struct EditProfileView: View {
    @EnvironmentObject var client: DaemonClient
    @Environment(\.dismiss) private var dismiss
    let profileName: String
    let onSaved: () -> Void

    @State private var content: String = ""
    @State private var loaded = false
    @State private var saved = false

    var body: some View {
        VStack(spacing: WgSpace.l) {
            Text("编辑 \(profileName)").font(.title2).fontWeight(.semibold)

            if !loaded {
                ProgressView("加载配置...")
            } else {
                TextEditor(text: $content)
                    .font(.system(.body, design: .monospaced))
                    .wgPadding(.s)
                    .wgSettingsPanelSurface()

                if saved {
                    Label("已保存", systemImage: "checkmark.circle.fill")
                        .foregroundStyle(.green)
                        .transition(.scale.combined(with: .opacity))
                }

                HStack {
                    Button("取消") { dismiss() }
                        .buttonStyle(.bordered)
                    Spacer()
                    Button("保存") {
                        Task {
                            await client.updateProfile(name: profileName, content: content)
                            withAnimation { saved = true }
                            onSaved()
                            try? await Task.sleep(nanoseconds: 1_000_000_000)
                            dismiss()
                        }
                    }
                    .buttonStyle(.borderedProminent)
                    .disabled(content.isEmpty)
                }
            }
        }
        .wgPadding(.m)
        .frame(width: 520, height: 500)
        .task {
            content = await client.loadProfileContent(name: profileName)
            loaded = true
        }
        .animation(.spring(response: 0.4), value: saved)
    }
}
