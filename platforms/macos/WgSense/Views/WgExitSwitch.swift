import SwiftUI

/// VPN 的两个出口：同一时刻只有一个接管流量，只能切换。
enum WgExit: String, CaseIterable, Identifiable {
    case axis, mihomo, none
    static let allCases: [WgExit] = [.axis, .mihomo]
    var id: String { rawValue }

    var title: String {
        switch self {
        case .none: return String(localized: "未选择出口", bundle: .wgLocalized)
        case .axis: return "AXIS"
        case .mihomo: return "mihomo"
        }
    }

    var code: String {
        switch self {
        case .none: return "—"
        case .axis: return "AX"
        case .mihomo: return "MH"
        }
    }

    var isTunnel: Bool { self == .axis }
}

/// 出口标识：单色、跟随前景色（图纸语言只有黑白灰）。
struct WgExitLogo: View {
    var exit: WgExit
    var size: CGFloat = 14

    var body: some View {
        Group {
            switch exit {
            case .none: Image(systemName: "network").resizable().scaledToFit()
            case .axis, .mihomo: Image(exit == .axis ? "ExitXtrim" : "ExitMihomo")
                .renderingMode(.template).resizable().interpolation(.high).scaledToFit()
            }
        }
        .frame(width: size, height: size)
        .accessibilityLabel(Text(verbatim: exit.title))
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

/// 查看的出口不是正在用的出口时，这个出口主卡的主操作：切换到它（原来单独的切换条已并进主卡）。
struct WgExitSwitchButton: View {
    @EnvironmentObject var client: DaemonClient
    var exit: WgExit

    var body: some View {
        Button {
            Task { await client.setExit(exit) }
        } label: {
            Text(verbatim: String(localized: "切换到 \(exit.title)", bundle: .wgLocalized))
        }
        .buttonStyle(WgCapsuleButtonStyle(tint: WgInk.signal))
        .disabled(!client.exitAvailable(exit) || client.switchingExit != nil)
    }
}

extension DaemonClient {
    /// 主卡里「未使用」下面的一句：正在用哪个出口、切过来会发生什么。
    func exitSwitchNote(_ exit: WgExit) -> String {
        if currentExit == .none { return currentExit.title }
        return String(localized: "正在使用 \(currentExit.title)", bundle: .wgLocalized) + " · " + switchConsequence(exit)
    }

    private func switchConsequence(_ exit: WgExit) -> String {
        let available = exitAvailable(exit)
        switch exit {
        case .axis where !available:
            return String(localized: "这份网络服务没有内置 axis-tun", bundle: .wgLocalized)
        case .axis where axis?.configured != true:
            return String(localized: "切换到 AXIS（实验性）：先在配置页导入并切换到一份 AXIS 配置", bundle: .wgLocalized)
        case .axis:
            return String(localized: "切换到 AXIS（实验性）：先断开当前出口，再连接 AXIS 隧道", bundle: .wgLocalized)
        case .mihomo where !available:
            return String(localized: "这份网络服务没有内置 mihomo 内核", bundle: .wgLocalized)
        case .mihomo where status?.exit == nil:
            return String(localized: "切换到 mihomo：先断开 AXIS、更新网络服务，再启用 mihomo", bundle: .wgLocalized)
        default:
            return String(localized: "切换会先断开 \(currentExit.title)，再启用 \(exit.title)", bundle: .wgLocalized)
        }
    }
}
