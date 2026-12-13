// Package tunnel 封装 WireGuard 隧道管理。
// 桌面端通过 wireguard-go + 系统 VPN 框架实现；移动端通过 gomobile 绑定。
package tunnel

// State 是隧道状态。
type State string

const (
	StateConnected    State = "Connected"
	StateDisconnected State = "Disconnected"
	StateConnecting   State = "Connecting"
	StateUnknown      State = "Unknown"
)

// Manager 管理 WireGuard 隧道。
type Manager interface {
	// Connect 连接指定隧道。
	Connect(service string) error
	// Disconnect 断开指定隧道。
	Disconnect(service string) error
	// Status 查询隧道状态。
	Status(service string) (State, error)
	// DiscoverServices 发现系统中的 WG 隧道名列表。
	DiscoverServices() ([]string, error)
	// ConfigDir 返回配置文件目录路径。
	ConfigDir() string
	// SaveProfile 将 .conf 文本保存为 profile 文件。
	SaveProfile(name, content string) error
	// LoadProfileContent 读取 profile 的 .conf 文本。
	LoadProfileContent(name string) (string, error)
	// DeleteProfile 删除 profile 文件。
	DeleteProfile(name string) error
	// InterfaceBytes 返回 utun 接口的累计发送/接收字节数。
	InterfaceBytes(service string) (tx uint64, rx uint64)
}

// RuntimeStats describes the live WireGuard device state when the platform
// manager can expose it. It is intentionally optional so non-darwin and tests
// can keep the smaller Manager surface.
type RuntimeStats struct {
	InterfaceName     string
	LastHandshakeUnix int64
	PeerTxBytes       uint64
	PeerRxBytes       uint64
	// BindRebinds 是发包地址失效后重建 UDP bind 的累计次数。持续增长说明
	// 当前网络频繁切换；始终为 0 说明没有遇到过该故障。
	BindRebinds int
	// Backend 是数据面：wireguard 或 axis。
	Backend string
	// ProtocolVersion 只有 AXIS 报（目前是 2）。
	ProtocolVersion int
	// Paths 是 AXIS 每条路径的状态；WireGuard 为空。
	Paths []PathStat
}

type RuntimeStatsProvider interface {
	RuntimeStats(service string) (RuntimeStats, error)
}

// New 返回当前平台的 Manager。configDir 是 .conf 配置文件目录。
func New(configDir string) Manager {
	return newPlatformManager(configDir)
}
