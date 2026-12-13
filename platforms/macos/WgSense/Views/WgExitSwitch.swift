import SwiftUI

/// VPN 的三个出口：同一时刻只有一个接管流量，只能切换。
enum WgExit: String, CaseIterable, Identifiable {
    case wireguard, axis, mihomo
    var id: String { rawValue }

    var title: String {
        switch self {
        case .wireguard: return "WireGuard"
        case .axis: return "AXIS"
        case .mihomo: return "mihomo"
        }
    }

    var code: String {
        switch self {
        case .wireguard: return "WG"
        case .axis: return "AX"
        case .mihomo: return "MH"
        }
    }

    /// 由隧道承载的出口（WireGuard / AXIS）：守护、暂停、连接 / 断开对它们生效。
    var isTunnel: Bool { self != .mihomo }
}

/// 出口标识：单色、跟随前景色（图纸语言只有黑白灰）。
/// WireGuard 的龙与 mihomo 的猫取自各自官方标识，抽成单色剪影；
/// AXIS 是 Xtrim 自己的协议，用 Xtrim 品牌标识的剪影（几何取自 branding/GenerateAppIcon.swift）。
struct WgExitLogo: View {
    var exit: WgExit
    var size: CGFloat = 14

    var body: some View {
        Group {
            switch exit {
            case .wireguard: Image("ExitWireGuard").renderingMode(.template).resizable().interpolation(.high).scaledToFit()
            case .axis: XtrimMark().fill(.foreground)
            case .mihomo: Image("ExitMihomo").renderingMode(.template).resizable().interpolation(.high).scaledToFit()
            }
        }
        .frame(width: size, height: size)
        .accessibilityLabel(Text(verbatim: exit.title))
    }
}

/// Xtrim 品牌标识「双侧贯穿」的单色剪影：两块交错斜面 + 右上短线，去掉圆角底板。
/// 坐标与 branding/wgsense-icon.svg（由 GenerateAppIcon.swift 生成）相同，裁在底板范围内。
struct XtrimMark: Shape {
    private static let tile = CGRect(x: 102, y: 104, width: 1050, height: 1044)
    private static let polygons: [[CGPoint]] = [
        [(474, 599), (574, 359), (740, 277), (619, 598), (1152, 461), (1152, 588), (574, 738), (600, 649), (533, 665), (560, 579)],
        [(102, 700), (474, 599), (433, 714), (588, 677), (509, 886), (318, 966), (403, 764), (102, 840)],
        [(742, 479), (1027, 403), (1027, 461), (742, 534)],
    ].map { $0.map { CGPoint(x: $0.0, y: $0.1) } }

    func path(in rect: CGRect) -> Path {
        let t = Self.tile
        let scale = min(rect.width / t.width, rect.height / t.height)
        let dx = rect.midX - t.midX * scale, dy = rect.midY - t.midY * scale
        var path = Path()
        for poly in Self.polygons {
            path.addLines(poly.map { CGPoint(x: $0.x * scale + dx, y: $0.y * scale + dy) })
            path.closeSubpath()
        }
        return path
    }
}

/// 出口标签：三段平行排列。点一段只是查看那个出口的页面，不会切换出口——
/// 真正切换要点页面里的「切换到 …」按钮（误点标签不会断开当前连接）。
/// 正在使用的出口带一个实心点，正在查看的那段是白色弱玻璃。
struct WgExitSwitch: View {
    @EnvironmentObject var client: DaemonClient
    @Binding var viewing: WgExit
    var compact = false
    var isEnabled = true

    var body: some View {
        HStack(spacing: WgSpace.xs) {
            ForEach(WgExit.allCases) { exit in
                segment(exit)
            }
        }
    }

    private func segment(_ exit: WgExit) -> some View {
        let selected = exit == viewing
        let inUse = exit == client.currentExit
        let switching = client.switchingExit == exit
        let available = client.exitAvailable(exit)
        let shape = ChamferShape(tr: WgInk.cutControl)
        return Button {
            withAnimation(.easeInOut(duration: 0.15)) { viewing = exit }
        } label: {
            // 紧凑形态只放标识；常规形态标识 + 全名
            HStack(spacing: WgSpace.s) {
                WgExitLogo(exit: exit, size: compact ? 22 : 22)
                if !compact {
                    Text(verbatim: exit.title)
                        .font(.system(size: WgType.title, weight: selected ? .semibold : .medium))
                }
                if inUse {
                    Circle().fill(WgInk.signal).frame(width: 6, height: 6)
                        .accessibilityLabel(Text("使用中"))
                }
            }
            // 当前出口墨色，其余淡一档：一眼看出哪个在用
            .foregroundStyle(selected ? WgInk.ink : (available ? WgInk.ink3 : WgInk.ink4))
            .frame(maxWidth: .infinity)
            .frame(height: compact ? 38 : 48)
            .background {
                if selected {
                    Color.clear.wgGlassAccent(shape)
                } else {
                    WgShapePlate(shape: shape, fill: .clear, border: WgInk.rule, highlight: .clear)
                }
            }
            .overlay {
                // 切换进行中：亮线沿这一段的外框绕行，完成即消失
                if switching {
                    WgPerimeterRunner(shape: shape, color: WgInk.ink, lineWidth: 1.5, period: 1.0, length: 0.25)
                }
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(!isEnabled || selected)
        .help(inUse ? String(localized: "\(exit.title)：正在使用", bundle: .wgLocalized) : String(localized: "查看 \(exit.title)（不会切换出口）", bundle: .wgLocalized))
    }
}

/// 查看的出口不是正在用的出口时，页面顶部的切换条：说明后果，给一个明确的切换按钮。
struct WgExitApplyBar: View {
    @EnvironmentObject var client: DaemonClient
    var exit: WgExit

    var body: some View {
        let available = client.exitAvailable(exit)
        HStack(spacing: WgSpace.m) {
            WgExitLogo(exit: exit, size: 18)
            VStack(alignment: .leading, spacing: WgSpace.xs) {
                Text(verbatim: String(localized: "正在使用 \(client.currentExit.title)", bundle: .wgLocalized))
                    .font(.system(size: WgType.body, weight: .medium))
                Text(verbatim: note(available: available))
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            Spacer(minLength: 0)
            Button {
                Task { await client.setExit(exit) }
            } label: {
                Text(verbatim: String(localized: "切换到 \(exit.title)", bundle: .wgLocalized))
            }
            .buttonStyle(WgCapsuleButtonStyle(tint: WgInk.signal))
            .disabled(!available || client.switchingExit != nil)
        }
        .wgPadding(.m)
        .frame(maxWidth: .infinity, alignment: .leading)
        .wgInteractiveSurface(cornerRadius: WgDesign.cardRadius)
    }

    private func note(available: Bool) -> String {
        switch exit {
        case .axis where !available:
            return String(localized: "这份网络服务没有内置 axis-tun", bundle: .wgLocalized)
        case .axis where client.axis?.configured != true:
            return String(localized: "切换到 AXIS（实验性）：先在 AXIS 页导入并选用一份 AXIS 配置", bundle: .wgLocalized)
        case .axis:
            return String(localized: "切换到 AXIS（实验性）：先断开当前出口，再连接 AXIS 隧道", bundle: .wgLocalized)
        case .mihomo where !available:
            return String(localized: "这份网络服务没有内置 mihomo 内核", bundle: .wgLocalized)
        case .mihomo where client.status?.exit == nil:
            return String(localized: "切换到 mihomo：先断开 WireGuard、更新网络服务，再启用 mihomo", bundle: .wgLocalized)
        default:
            return String(localized: "切换会先断开 \(client.currentExit.title)，再启用 \(exit.title)", bundle: .wgLocalized)
        }
    }
}
