import SwiftUI

// VPN 板块：三个出口（WireGuard / AXIS / mihomo）互斥，只能切换。
// 顶部是出口切换，下面是当前出口的子页；切换由网络服务先拆旧出口再起新出口。
// 本阶段只做手动切换；AXIS 为实验性（协议仍可能变化，需要 AXIS 服务端）。
struct VPNView: View {
    @EnvironmentObject var client: DaemonClient
    /// 正在查看的出口页；nil = 跟随正在使用的出口。点标签只改这里，不切换出口。
    @State private var viewing: WgExit?

    var body: some View {
        let exit = viewing ?? client.displayedExit
        return VStack(alignment: .leading, spacing: WgSpace.m) {
            WgPageHeader(title: "VPN", subtitleText: "WGSENSE · EXIT · \(exit.code)", word: "VPN") { EmptyView() }
            VStack(alignment: .leading, spacing: WgSpace.s) {
                WgExitSwitch(viewing: Binding(get: { exit }, set: { viewing = $0 }))
                Text(verbatim: switchNote(exit))
                    .font(.system(size: WgType.body))
                    .foregroundStyle(.secondary)
                    .wgPadding(.horizontal, .xs)
            }
            if exit != client.currentExit && client.switchingExit == nil {
                WgExitApplyBar(exit: exit)
            }
            Group {
                switch exit {
                case .wireguard: OverviewView(showsHeader: false)
                case .axis: AXISView()
                case .mihomo: MihomoView(showsHeader: false)
                }
            }
            .id(exit)
        }
        .frame(maxWidth: WgLayout.pageMaxWidth, alignment: .topLeading)
        .frame(maxWidth: .infinity, alignment: .top)
        .task {
            await client.fetchMihomo()
            await client.fetchAXIS()
        }
        // 切换完成：回到「跟随正在使用的出口」
        .onChange(of: client.currentExit) { _, now in if viewing == now { viewing = nil } }
    }

    private func switchNote(_ exit: WgExit) -> String {
        if let target = client.switchingExit {
            return (client.exitProgress ?? String(localized: "正在切换到 \(target.title)", bundle: .wgLocalized)) + " …"
        }
        if client.status?.exit == nil { return String(localized: "运行中的网络服务还不支持切换出口；点 mihomo 会先更新网络服务再切换", bundle: .wgLocalized) }
        return String(localized: "三个出口互斥，同一时刻只有一个接管流量。点上面的标签只是查看，切换要点页面里的「切换到」。", bundle: .wgLocalized)
    }
}
