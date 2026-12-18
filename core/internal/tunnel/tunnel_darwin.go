// Package tunnel 的 macOS 实现:基于 wireguard-go + utun。
// 注意:CreateTUN 和配置 IP/路由需要 root，开发阶段用 sudo 跑 daemon。
// 阶段 1 后期迁移到 NetworkExtension 后不再需要 root。
//
// 重要设计决策：
//  1. wireguard-go + utun 无法像 NetworkExtension 一样把 DNS 绑定到 VPN
//     配置，因此连接成功后临时接管当前物理网络服务的 DNS，并在断开/退出时
//     恢复原始设置。
//  2. endpoint 排除路由在 BindUpdate 之前添加 — 确保 WG UDP 握手包走物理接口。
//  3. daemon 统一处理退出信号，通过策略引擎串行清理路由和 DNS。
package tunnel

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"net"
	"net/netip"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"syscall"
	"time"

	"golang.zx2c4.com/wireguard/conn"
	"golang.zx2c4.com/wireguard/device"
	"golang.zx2c4.com/wireguard/tun"

	"github.com/wgsense/core/internal/config"
	"github.com/wgsense/core/internal/engineupdate"
)

type darwinManager struct {
	dev              *device.Device
	tunName          string
	configDir        string
	origGateway      string        // 建隧道前的物理网关
	physIface        string        // 物理接口名（en0/en1）
	addedRoutes      []routeEntry  // 已添加的路由（断开时清理）
	dnsSnapshot      *dnsSnapshot  // 已替换 DNS 时的原始设置
	cleaned          bool          // 防止重复 cleanup
	hasIPv6          bool          // TUN 是否配置了 IPv6 地址
	bindWatch        *bindWatchdog // 发包地址失效时重建 UDP bind，见 rebind_darwin.go
	ipv6             *ipv6Switch   // 全局隧道的公网 IPv6，见 ipv6_darwin.go
	stateHook        func()        // 隧道建立/拆除后回调（出站拦截跟随隧道状态）
	updates          *engineupdate.Manager
	axis             *axisProc    // AXIS 数据面：axis-tun 子进程，见 axis.go；与 dev 二选一
	axisDir          string       // 释放 axis-tun 与生成配置的目录（root 运行时为 root 专属目录）
	axisSettings     AXISSettings // 数据面等设置，见 axis_darwin.go；读写持 infoMu
	axisKernel       bool         // 在跑的 axis-tun 走内核态（网卡是内核扩展的 axisN）
	axisSettingsPath string
	logf             func(string, ...any)

	// 以下供 Coverage 展示，状态接口会并发读取。
	infoMu        sync.Mutex
	meshActive    *axisProc
	meshEffective string
	ipv6Settings  IPv6Settings
	fullTunnel    bool
	ipv6Addr      string // 隧道 IPv6 地址
	ipv6Derived   bool   // 按约定推出（不是配置里写的）
	endpointIPs   []string
	localNet      string
	dnsServers    []string
	dnsService    string
}

type routeEntry struct {
	cidr string
	gw   string // 网关 IP（空=interface 路由）
	dev  string // 接口名
}

type dnsSnapshot struct {
	Service string   `json:"service"`
	Servers []string `json:"servers"`
}

func newPlatformManager(configDir string) Manager {
	// 上次 daemon 被强杀会残留 IPv6 拒绝路由，不清掉则不连隧道时 IPv6 也不通。
	settings := DefaultIPv6Settings()
	clearStaleIPv6Routes(settings.ProbeTargets)
	m := &darwinManager{configDir: configDir, bindWatch: newBindWatchdog(), ipv6Settings: settings,
		axisDir: defaultAXISDir(configDir), logf: func(f string, a ...any) { log.Printf("[tunnel] "+f, a...) }}
	// 上次 daemon 被强杀会留下 axis-tun（还占着 utun 和监听端口）。
	stopStaleAXIS(m.axisPidPath(), m.logf)
	return m
}

// AXISRootDir 是 root 服务释放 axis-tun 的目录：root 不能执行放在用户可改位置的程序。
const AXISRootDir = "/Library/Application Support/WgSense/axis"

func defaultAXISDir(configDir string) string {
	if os.Geteuid() == 0 {
		return AXISRootDir
	}
	return filepath.Join(filepath.Dir(configDir), "axis-run")
}

// SetLogf 让 axis-tun 的输出和生命周期事件进 Xtrim 的日志。
func (m *darwinManager) SetLogf(fn func(string, ...any)) {
	if fn != nil {
		m.logf = fn
	}
}

// SetAXISDir 指定释放 axis-tun 的目录（daemon 按 mihomo 同样的规则选）。
func (m *darwinManager) SetAXISDir(dir string) {
	if dir != "" && dir != m.axisDir {
		m.axisDir = dir
		stopStaleAXIS(m.axisPidPath(), m.logf)
	}
}

func (m *darwinManager) axisPidPath() string  { return filepath.Join(m.axisDir, "axis-tun.pid") }
func (m *darwinManager) axisConfPath() string { return filepath.Join(m.axisDir, "axis0.conf") }

// ConnectWithProfile 用配置 profile 启动 WG 隧道(wireguard-go + utun)。
// 需要 root(CreateTUN + ifconfig + route)。
func (m *darwinManager) ConnectWithProfile(profile *config.Profile) error {
	return m.connectProfile(profile, nil)
}

// connectProfile 建隧道。ax 为 nil 用 wireguard-go；否则起 axis-tun 子进程。
// 两者只在「数据面」不同：排除路由、地址、路由、IPv6、DNS 走同一套。
func (m *darwinManager) connectProfile(profile *config.Profile, ax *axisProfile) error {
	// Check before cleanup or DNS restoration: an existing system VPN owns
	// its network state even if its imported profile is named WgSense-default.
	if err := ensureNoActiveSystemVPN(); err != nil {
		return err
	}
	if m.dev != nil || m.axis != nil || len(m.addedRoutes) > 0 || m.dnsSnapshot != nil || m.ipv6 != nil {
		log.Printf("[tunnel] 连接前发现残留隧道状态，先清理旧 TUN")
		m.cleanup()
	}
	// 重置 cleanup 标志，允许新一轮清理
	m.cleaned = false
	m.hasIPv6 = false
	if err := restoreStaleDNS(m.configDir); err != nil {
		log.Printf("[tunnel] 启动前恢复残留 DNS 失败: %v", err)
	}

	// 0. 获取物理网络信息（必须在路由表变更前）
	gw, err := getDefaultGateway()
	if err != nil {
		return fmt.Errorf("获取物理网关: %w", err)
	}
	m.origGateway = gw

	iface, err := getDefaultInterface()
	if err != nil {
		return fmt.Errorf("获取物理接口: %w", err)
	}
	m.physIface = iface
	log.Printf("[tunnel] 物理接口=%s 网关=%s", iface, gw)

	// 1. 解析 endpoint IP 并添加排除路由（在创建 TUN 之前，确保后续 UDP 包走物理接口）
	var endpointIP string
	var axisEndpoints [][]string
	if ax != nil {
		var err error
		if axisEndpoints, err = m.routeAXISEndpoints(*ax, gw); err != nil {
			m.cleanup()
			return err
		}
	}
	for i, peer := range profile.Peers {
		if ax != nil {
			break
		}
		if peer.Endpoint != "" {
			ip, err := resolveEndpoint(peer.Endpoint)
			if err != nil {
				return fmt.Errorf("解析 endpoint %s: %w", peer.Endpoint, err)
			}
			endpointIP = ip
			m.setInfo(func() { m.endpointIPs = []string{ip} })
			log.Printf("[tunnel] endpoint %s → %s", peer.Endpoint, ip)

			// 把 endpoint 从 host:port 替换为 ip:port，避免 wireguard-go 内部再解析域名
			host, port, _ := net.SplitHostPort(peer.Endpoint)
			if host != ip {
				profile.Peers[i].Endpoint = ip + ":" + port
				log.Printf("[tunnel] UAPI endpoint 改为 IP: %s", profile.Peers[i].Endpoint)
			}

			// endpoint 排除路由：走物理网关，不走隧道
			if err := m.addExclusionRoute(endpointIP, gw); err != nil {
				return fmt.Errorf("endpoint 排除路由 %s: %w", endpointIP, err)
			}
			break
		}
	}

	// 2. 添加本地网段排除路由（局域网设备不走隧道）
	if localNet, err := getLocalNetwork(); err == nil {
		if err := m.addExclusionRoute(localNet, ""); err != nil {
			log.Printf("[tunnel] 本地网段排除失败（非致命）: %v", err)
		} else {
			m.setInfo(func() { m.localNet = localNet })
			log.Printf("[tunnel] 本地网段排除: %s → %s", localNet, m.physIface)
		}
	}

	// 全局隧道：IPv6 也交给隧道，能不能出网由 ipv6Switch 探测决定。
	fullTunnel := false
	for i, peer := range profile.Peers {
		if isFullTunnel(peer.AllowedIPs) {
			fullTunnel = true
			profile.Peers[i].AllowedIPs = ensureAllowedIPv6(peer.AllowedIPs)
		}
	}

	if ax != nil {
		// 3-5. AXIS：axis-tun 自己建 utun、发起握手；Table = off 且不给地址，其余归下面的步骤。
		// 不接 bindWatch：AXIS 自己处理路径变化。
		if err := m.startAXIS(profile, *ax, axisEndpoints); err != nil {
			m.cleanup()
			return err
		}
	} else {
		// 3. 创建 TUN
		tunDev, err := tun.CreateTUN("utun", profile.Interface.MTU)
		if err != nil {
			m.cleanup()
			return fmt.Errorf("创建 TUN: %w", err)
		}
		m.tunName, _ = tunDev.Name()
		log.Printf("[tunnel] TUN=%s 已创建", m.tunName)

		// 4. 创建 WG 设备。日志器同时承担发包失效的探测，见 rebind_darwin.go。
		m.dev = device.NewDevice(tunDev, conn.NewDefaultBind(), newDeviceLogger(m.bindWatch))
		m.bindWatch.attach(m.dev)

		// 5. IPC 配置（IpcSet 内部会触发 BindUpdate + 握手发起，不需要再显式调用 BindUpdate）
		uapi := buildUAPI(profile)
		log.Printf("[tunnel] 应用 WireGuard 配置：%d 个 peer", len(profile.Peers))
		if err := m.dev.IpcSet(uapi); err != nil {
			m.cleanup()
			return fmt.Errorf("IPC 配置: %w", err)
		}
		log.Printf("[tunnel] IpcSet 完成（含内部 BindUpdate + 握手发起）")
	}

	// AXIS 内核态的网卡（内核扩展的 axisN）只挂了 IPv4：不配 IPv6 地址，公网 IPv6 一律拦截，程序改走 IPv4。
	ipv4Only := m.axis != nil && m.axisKernel
	addresses := profile.Interface.Address
	if ipv4Only {
		addresses = ipv4Addresses(addresses)
		log.Printf("[tunnel] AXIS 内核态网卡只支持 IPv4：不配隧道 IPv6，公网 IPv6 拦截")
	}

	// 7. 配置 TUN IP。WireGuard Address 可包含多个 CIDR，例如 IPv4 + IPv6。
	if addresses != "" {
		hasIPv6, err := configureInterfaceAddresses(m.tunName, addresses)
		if err != nil {
			m.cleanup()
			return fmt.Errorf("配置 TUN IP: %w", err)
		}
		m.hasIPv6 = hasIPv6
		log.Printf("[tunnel] TUN IP: %s", addresses)
	}
	ipv6 := m.IPv6Settings()
	ipv6Addr, derived := configuredIPv6(addresses), false
	if fullTunnel && ipv6Addr == "" && !ipv4Only {
		if auto := autoIPv6Address(ipv6.Prefix, profile.Interface.Address); auto != "" {
			if err := configureInterface(m.tunName, auto); err != nil {
				m.cleanup()
				return fmt.Errorf("配置隧道 IPv6 %s: %w", auto, err)
			}
			ipv6Addr, derived = auto, true
			m.hasIPv6 = true
			log.Printf("[tunnel] 隧道 IPv6（按约定推出）: %s", auto)
		}
	}
	m.setInfo(func() { m.fullTunnel, m.ipv6Addr, m.ipv6Derived = fullTunnel, ipv6Addr, derived })

	// 8. 等待握手（IpcSet 已自动发起握手，不需要外部流量触发）
	//    不加任何路由 → 握手失败时不影响网络
	log.Printf("[tunnel] 等待握手（最多 15s）...")
	handshakeOK := m.waitForHandshake(15 * time.Second)
	if !handshakeOK {
		m.cleanup()
		return fmt.Errorf("%s 握手失败（15s 内无响应）", m.backendTitle())
	}
	log.Printf("[tunnel] ✅ 握手成功，添加全量路由")

	// 9. 握手成功，添加全量隧道路由（0.0.0.0/0 拆分为 0/1 + 128.0/1）
	for _, peer := range profile.Peers {
		for _, cidr := range plannedTunnelRoutes(peer.AllowedIPs, m.hasIPv6) {
			if err := m.addTunnelRoute(cidr); err != nil {
				m.cleanup()
				return fmt.Errorf("添加隧道路由 %s: %w", cidr, err)
			}
		}
	}
	log.Printf("[tunnel] 全量隧道路由已添加 (0/1 + 128.0/1 → %s)", m.tunName)

	// 10. 全局隧道的公网 IPv6：先拒绝，探测隧道能出网再切进隧道。
	if fullTunnel {
		sw := newIPv6Switch(m.tunName, func() []string { return m.IPv6Settings().ProbeTargets })
		if err := sw.start(ipv6.Mode == IPv6ModeBlock || ipv4Only); err != nil {
			m.cleanup()
			return fmt.Errorf("公网 IPv6 路由: %w", err)
		}
		m.setInfo(func() { m.ipv6 = sw })
	}

	m.applyProfileDNS(profile.Interface.DNS)
	m.notifyState()
	return nil
}

// waitForHandshake 等待 wireguard-go 设备完成握手。
// waitForHandshake 轮询 IPC 判断握手是否完成。
// IpcSet 创建 peer 时会自动发送 handshake initiation，不需要外部触发。
// 不依赖 ping（避免与 Clash fake-ip 等代理工具冲突）。
func (m *darwinManager) waitForHandshake(timeout time.Duration) bool {
	deadline := time.Now().Add(timeout)

	for time.Now().Before(deadline) {
		if m.axis != nil && m.axis.exited() {
			return false
		}
		if ipc, err := m.ipcGet(); err == nil && uapiHandshakeDone(ipc) {
			return true
		}
		time.Sleep(500 * time.Millisecond)
	}
	return false
}

// ipcGet 读当前数据面的 UAPI 状态（wireguard-go 的 IpcGet 或 axis-tun 的套接字）。
func (m *darwinManager) ipcGet() (string, error) {
	switch {
	case m.axis != nil:
		return m.axis.uapiGet()
	case m.dev != nil:
		return m.dev.IpcGet()
	}
	return "", errors.New("隧道未建立")
}

func (m *darwinManager) backendTitle() string {
	if m.axis != nil {
		return "AXIS"
	}
	return "WG"
}

// Connect 按 service 名连接:从 configDir 加载 {service}.conf → ConnectWithProfile。
func (m *darwinManager) Connect(service string) error {
	if IsAXISService(service) {
		return m.connectAXIS(service)
	}
	confPath, err := resolveProfilePath(m.configDir, service)
	if err != nil {
		return err
	}
	if raw, err := os.ReadFile(confPath); err == nil && DetectProfileKind(string(raw)) == ProfileKindAXIS {
		return fmt.Errorf("配置 %s 是 AXIS 配置，不能用 WireGuard 连接：请切换到 AXIS 出口，或在配置页选用一份 WireGuard 配置", filepath.Base(confPath))
	}
	profile, err := config.ParseFile(confPath)
	if err != nil {
		return fmt.Errorf("加载配置 %s: %w", confPath, err)
	}
	if err := checkProfileComplete(profile); err != nil {
		return fmt.Errorf("配置 %s: %w", filepath.Base(confPath), err)
	}
	return m.ConnectWithProfile(profile)
}

// checkProfileComplete 在连接前拦下空配置，否则要等 15 秒才报一个无关的握手失败。
func checkProfileComplete(profile *config.Profile) error {
	if profile.Interface.PrivateKey == "" || len(profile.Peers) == 0 {
		return errors.New("内容是空的或不完整：缺少 PrivateKey 或 [Peer]，请重新导入")
	}
	return nil
}

// resolveProfilePath 找到 service 对应的配置文件。service 的文件不存在时：
// 只有一份配置就用它（导入后还没点过「切换」），多份则要用户选，不替用户猜。
func resolveProfilePath(dir, service string) (string, error) {
	path := filepath.Join(dir, service+".conf")
	if _, err := os.Stat(path); !errors.Is(err, os.ErrNotExist) {
		return path, nil
	}
	entries, err := os.ReadDir(dir)
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return "", fmt.Errorf("读取配置目录 %s: %w", dir, err)
	}
	var confs []string
	for _, e := range entries {
		if !e.IsDir() && strings.HasSuffix(e.Name(), ".conf") {
			confs = append(confs, e.Name())
		}
	}
	switch len(confs) {
	case 0:
		return "", errors.New("还没有配置：请先导入 .conf 或用向导新建")
	case 1:
		log.Printf("[tunnel] 未选用配置，使用唯一的配置 %s", confs[0])
		return filepath.Join(dir, confs[0]), nil
	default:
		return "", fmt.Errorf("有 %d 份配置但都未选用：请在配置列表点「切换」选一份", len(confs))
	}
}

func (m *darwinManager) Disconnect(service string) error {
	m.cleanup()
	return nil
}

// Status 同一时刻只有一条隧道。问的是 AXIS 而在跑的是 WireGuard（或反过来）算断开，
// 引擎据此拆掉另一种再连；axis-tun 崩溃退出也算断开，守护会按策略重连。
func (m *darwinManager) Status(service string) (State, error) {
	switch {
	case m.axis != nil:
		if !IsAXISService(service) || m.axis.exited() {
			return StateDisconnected, nil
		}
		return StateConnected, nil
	case m.dev != nil:
		if IsAXISService(service) {
			return StateDisconnected, nil
		}
		return StateConnected, nil
	}
	return StateDisconnected, nil
}

func (m *darwinManager) RuntimeStats(service string) (RuntimeStats, error) {
	if m.dev == nil && m.axis == nil {
		return RuntimeStats{}, nil
	}
	ipc, err := m.ipcGet()
	if err != nil {
		return RuntimeStats{}, err
	}
	stats := parseUAPIStats(ipc)
	stats.InterfaceName = m.tunName
	if m.axis != nil {
		stats.Backend = "axis"
	} else {
		stats.Backend = "wireguard"
		stats.BindRebinds = m.bindWatch.rebindCount()
	}
	return stats, nil
}

// DiscoverServices 扫描 configDir 的 .conf 文件，返回 profile 名列表。
func (m *darwinManager) DiscoverServices() ([]string, error) {
	entries, err := os.ReadDir(m.configDir)
	if err != nil {
		return nil, err
	}
	var services []string
	for _, e := range entries {
		if !e.IsDir() && strings.HasSuffix(e.Name(), ".conf") {
			services = append(services, strings.TrimSuffix(e.Name(), ".conf"))
		}
	}
	return services, nil
}

// ConfigDir 返回配置文件目录路径。
func (m *darwinManager) ConfigDir() string {
	return m.configDir
}

// SaveProfile 将 .conf 文本保存为 {name}.conf。
func (m *darwinManager) SaveProfile(name, content string) error {
	path := filepath.Join(m.configDir, name+".conf")
	// AXIS 配置在 axis/ 子目录：子目录也要归配置目录的属主，App 才能在里面读写。
	if dir := filepath.Dir(path); dir != m.configDir {
		if err := os.MkdirAll(dir, 0755); err != nil {
			return err
		}
		if err := matchDirOwner(dir, m.configDir); err != nil {
			return err
		}
	}
	if err := os.MkdirAll(m.configDir, 0755); err != nil {
		return err
	}
	if err := writePrivateFile(path, []byte(content)); err != nil {
		return err
	}
	return matchDirOwner(path, m.configDir)
}

// matchDirOwner 让 daemon 代写的文件归配置目录的属主，否则 App 读不了 root 的 0600 文件。
func matchDirOwner(path, dir string) error {
	info, err := os.Stat(dir)
	if err != nil {
		return err
	}
	stat, ok := info.Sys().(*syscall.Stat_t)
	if !ok {
		return nil
	}
	return os.Chown(path, int(stat.Uid), int(stat.Gid))
}

// LoadProfileContent 读取 {name}.conf 的文本内容。
func (m *darwinManager) LoadProfileContent(name string) (string, error) {
	path := filepath.Join(m.configDir, name+".conf")
	data, err := os.ReadFile(path)
	if err != nil {
		return "", err
	}
	return string(data), nil
}

// DeleteProfile 删除 {name}.conf。
func (m *darwinManager) DeleteProfile(name string) error {
	path := filepath.Join(m.configDir, name+".conf")
	return os.Remove(path)
}

// InterfaceBytes 返回当前活跃网络接口的累计发送/接收字节数。
// 从所有非 loopback 接口中选取流量最大的一个，避免叠加导致数值虚高。
func (m *darwinManager) InterfaceBytes(_ string) (tx, rx uint64) {
	return getActiveInterfaceBytes()
}

// getActiveInterfaceBytes 通过 netstat -ib 读取所有非 lo 接口，
// 取 ibytes+obytes 最大的那个接口作为当前活跃网络接口。
func getActiveInterfaceBytes() (tx, rx uint64) {
	out, err := exec.Command("netstat", "-ib").Output()
	if err != nil {
		return 0, 0
	}
	var bestTx, bestRx, bestTotal uint64
	for _, line := range strings.Split(string(out), "\n") {
		fields := strings.Fields(line)
		if len(fields) < 10 {
			continue
		}
		name := fields[0]
		// 排除 loopback
		if name == "lo0" {
			continue
		}
		// 只看 Link 层行
		if !strings.HasPrefix(fields[2], "<Link") {
			continue
		}
		// 跳过没有流量的接口
		var ibytes, obytes uint64
		if v, err := parseUint(fields[6]); err == nil {
			ibytes = v
		}
		if v, err := parseUint(fields[9]); err == nil {
			obytes = v
		}
		total := ibytes + obytes
		if total > bestTotal {
			bestTotal = total
			bestTx = obytes
			bestRx = ibytes
		}
	}
	return bestTx, bestRx
}

func parseUint(s string) (uint64, error) {
	var v uint64
	_, err := fmt.Sscanln(s, &v)
	return v, err
}

// cleanup 清理所有资源：先恢复临时 DNS，再删除路由、关闭设备。
func (m *darwinManager) cleanup() {
	if m.cleaned {
		return
	}
	m.cleaned = true

	log.Printf("[tunnel] cleanup: 删除 %d 条路由", len(m.addedRoutes))

	if m.dnsSnapshot != nil {
		if err := restoreDNS(*m.dnsSnapshot); err != nil {
			log.Printf("[tunnel] 恢复 DNS 失败: %v", err)
		} else {
			_ = removeStoredDNSSnapshot(m.configDir)
			log.Printf("[tunnel] DNS 已恢复: %s", m.dnsSnapshot.Service)
		}
		m.dnsSnapshot = nil
	}

	if sw := m.ipv6; sw != nil {
		m.setInfo(func() { m.ipv6 = nil })
		sw.close()
	}

	// 删除所有已添加的路由（逆序）
	for i := len(m.addedRoutes) - 1; i >= 0; i-- {
		r := m.addedRoutes[i]
		deleteRoute(r)
	}
	m.addedRoutes = nil

	// 关闭 WG 设备（销毁 utun）。先摘掉看门狗，避免它对正在销毁的设备重建 bind。
	m.bindWatch.detach()
	if m.dev != nil {
		m.dev.Close()
		m.dev = nil
	}
	// 停 axis-tun（SIGTERM，它关掉 utun、删掉 UAPI 套接字），再删掉含私钥的生成配置。
	if m.axis != nil {
		m.axis.stop(5 * time.Second)
		m.axis = nil
		_ = os.Remove(m.axisPidPath())
	}
	_ = os.Remove(m.axisConfPath())
	m.setInfo(func() {
		m.meshActive, m.meshEffective = nil, ""
		m.fullTunnel, m.ipv6Addr, m.ipv6Derived = false, "", false
		m.endpointIPs, m.localNet, m.dnsServers, m.dnsService = nil, "", nil, ""
	})
	m.notifyState()
}

func (m *darwinManager) applyProfileDNS(rawDNS string) {
	servers := parseDNSServers(rawDNS)
	if len(servers) == 0 {
		return
	}
	if m.physIface == "" {
		log.Printf("[tunnel] 跳过 DNS 接管：物理接口未知")
		return
	}
	service, err := networkServiceForInterface(m.physIface)
	if err != nil {
		log.Printf("[tunnel] 查找 DNS 网络服务失败: %v", err)
		return
	}
	current, err := currentDNSServers(service)
	if err != nil {
		log.Printf("[tunnel] 读取当前 DNS 失败: %v", err)
		return
	}

	snapshot := dnsSnapshot{Service: service, Servers: current}
	if err := storeDNSSnapshot(m.configDir, snapshot); err != nil {
		log.Printf("[tunnel] 保存 DNS 快照失败: %v", err)
		return
	}

	args := append([]string{"-setdnsservers", service}, servers...)
	if out, err := exec.Command("networksetup", args...).CombinedOutput(); err != nil {
		_ = removeStoredDNSSnapshot(m.configDir)
		log.Printf("[tunnel] 设置 profile DNS 失败: %v output=%s", err, strings.TrimSpace(string(out)))
		return
	}
	m.dnsSnapshot = &snapshot
	m.setInfo(func() { m.dnsServers, m.dnsService = servers, service })
	log.Printf("[tunnel] DNS 已切换到 profile DNS: service=%s servers=%s", service, strings.Join(servers, ", "))
}

// addExclusionRoute 添加排除路由（不走隧道）。
// gw 非空时走网关，gw 空时走物理接口。
func (m *darwinManager) addExclusionRoute(cidr, gw string) error {
	var cmd *exec.Cmd
	if gw != "" {
		cmd = exec.Command("route", "-n", "add", "-host", cidr, gw)
	} else {
		cmd = exec.Command("route", "-n", "add", "-net", cidr, "-interface", m.physIface)
	}
	out, err := cmd.CombinedOutput()
	if err != nil {
		// "File exists" 不是错误（路由已存在）
		if strings.Contains(string(out), "File exists") {
			log.Printf("[tunnel] 路由已存在（跳过）: %s", cidr)
			return nil
		} else {
			return fmt.Errorf("%s: %s", strings.TrimSpace(string(out)), err)
		}
	}
	m.addedRoutes = append(m.addedRoutes, routeEntry{cidr: cidr, gw: gw, dev: m.physIface})
	log.Printf("[tunnel] 排除路由: %s via %s", cidr, gw)
	return nil
}

// addTunnelRoute 添加隧道路由。0.0.0.0/0 拆分为 0/1 + 128.0/1。
func (m *darwinManager) addTunnelRoute(cidr string) error {
	var cmd *exec.Cmd
	if strings.Contains(cidr, ":") {
		cmd = exec.Command("route", "-n", "add", "-inet6", cidr, "-interface", m.tunName)
	} else {
		cmd = exec.Command("route", "-n", "add", "-net", cidr, "-interface", m.tunName)
	}
	out, err := cmd.CombinedOutput()
	if err != nil {
		if strings.Contains(string(out), "File exists") {
			log.Printf("[tunnel] 隧道路由已存在（跳过）: %s", cidr)
			return nil
		} else {
			return fmt.Errorf("%s: %s", strings.TrimSpace(string(out)), err)
		}
	}
	m.addedRoutes = append(m.addedRoutes, routeEntry{cidr: cidr, gw: "", dev: m.tunName})
	return nil
}

// plannedTunnelRoutes expands default routes and drops an address family that
// is not configured on the tunnel. Fake-IP ranges are deliberately untouched:
// a local proxy owns those routes and sending them to a physical NIC breaks DNS.
func plannedTunnelRoutes(allowedIPs []string, hasIPv6 bool) []string {
	routes := make([]string, 0, len(allowedIPs)+2)
	for _, cidr := range allowedIPs {
		cidr = strings.TrimSpace(cidr)
		switch {
		case cidr == "":
			continue
		case cidr == "0.0.0.0/0":
			routes = append(routes, "0/1", "128.0/1")
		case cidr == "::/0":
			// 公网 IPv6 由 ipv6Switch 按探测结果接管
			continue
		case strings.Contains(cidr, ":") && !hasIPv6:
			continue
		default:
			routes = append(routes, cidr)
		}
	}
	return routes
}

// removeRoute 删除单条路由（不经过 addedRoutes 列表）。
func (m *darwinManager) removeRoute(r routeEntry) {
	var cmd *exec.Cmd
	if r.gw != "" {
		cmd = exec.Command("route", "-n", "delete", "-host", r.cidr, r.gw)
	} else if r.dev != "" {
		if strings.Contains(r.cidr, ":") {
			cmd = exec.Command("route", "-n", "delete", "-inet6", r.cidr, "-interface", r.dev)
		} else {
			cmd = exec.Command("route", "-n", "delete", "-net", r.cidr, "-interface", r.dev)
		}
	}
	if cmd != nil {
		_ = cmd.Run()
	}
}

// --- 网络工具函数 ---

// getDefaultGateway 获取物理接口的默认网关 IP（跳过 utun/bridge 等虚拟接口）。
func getDefaultGateway() (string, error) {
	return getPhysicalGatewayFromNetstat()
}

// getDefaultInterface 获取物理默认接口名（en0/en1 等），跳过 utun/bridge/pdp/ipsec。
func getDefaultInterface() (string, error) {
	out, err := exec.Command("netstat", "-rn", "-f", "inet").CombinedOutput()
	if err != nil {
		return "", err
	}
	// 第一优先：default 路由的接口
	for _, line := range strings.Split(string(out), "\n") {
		if !strings.HasPrefix(strings.TrimSpace(line), "default") {
			continue
		}
		fields := strings.Fields(line)
		if len(fields) < 4 {
			continue
		}
		iface := fields[len(fields)-1]
		if strings.HasPrefix(iface, "en") {
			return iface, nil
		}
	}
	// 回退：找路由表中第一个 en* 接口
	enIfaces := map[string]bool{}
	for _, line := range strings.Split(string(out), "\n") {
		fields := strings.Fields(line)
		if len(fields) < 4 {
			continue
		}
		iface := fields[len(fields)-1]
		if strings.HasPrefix(iface, "en") && iface != "" {
			enIfaces[iface] = true
		}
	}
	for iface := range enIfaces {
		return iface, nil
	}
	return "", fmt.Errorf("未找到物理默认接口")
}

// getPhysicalGatewayFromNetstat 从 netstat 输出中提取物理接口的网关。
// 优先匹配 default 路由；如果 default 被遮蔽（如已加 0/1 隧道路由），
// 回退到扫描 en 接口的路由条目提取网关。
func getPhysicalGatewayFromNetstat() (string, error) {
	out, err := exec.Command("netstat", "-rn", "-f", "inet").CombinedOutput()
	if err != nil {
		return "", err
	}
	// 第一优先：default 路由走 en* 接口
	for _, line := range strings.Split(string(out), "\n") {
		if !strings.HasPrefix(strings.TrimSpace(line), "default") {
			continue
		}
		fields := strings.Fields(line)
		if len(fields) < 4 {
			continue
		}
		iface := fields[len(fields)-1]
		if strings.HasPrefix(iface, "en") {
			return fields[1], nil
		}
	}
	// 回退：找任何 en* 接口的 UG/UGSc 路由（通常是局域网网关）
	for _, line := range strings.Split(string(out), "\n") {
		fields := strings.Fields(line)
		if len(fields) < 4 {
			continue
		}
		iface := fields[len(fields)-1]
		if !strings.HasPrefix(iface, "en") {
			continue
		}
		// 匹配含 G(gateway) 标志的路由
		if strings.Contains(fields[2], "G") && strings.Contains(fields[1], ".") {
			return fields[1], nil
		}
	}
	return "", fmt.Errorf("未找到物理网关")
}

// getLocalNetwork 获取默认接口的本地网段 CIDR（如 10.10.1.0/24 或 192.168.200.0/22）。
func getLocalNetwork() (string, error) {
	iface, err := getDefaultInterface()
	if err != nil {
		return "", err
	}
	netIface, err := net.InterfaceByName(iface)
	if err != nil {
		return "", err
	}
	addrs, err := netIface.Addrs()
	if err != nil {
		return "", err
	}
	for _, addr := range addrs {
		if ipnet, ok := addr.(*net.IPNet); ok {
			if ip4 := ipnet.IP.To4(); ip4 != nil {
				return ipnet.String(), nil
			}
		}
	}
	return "", fmt.Errorf("未找到 IPv4 地址")
}

// resolveEndpoint 将 host:port 的 host 解析为 IP。
func resolveEndpoint(endpoint string) (string, error) {
	host, _, err := net.SplitHostPort(endpoint)
	if err != nil {
		host = endpoint
	}
	ips, err := net.LookupHost(host)
	if err == nil {
		if ip := firstNonFakeIP(ips); ip != "" {
			return ip, nil
		}
	}

	bootstrapIPs, bootstrapErr := lookupEndpointWithBootstrapDNS(context.Background(), host)
	if bootstrapErr == nil {
		if ip := firstNonFakeIP(bootstrapIPs); ip != "" {
			return ip, nil
		}
	}

	if len(ips) > 0 {
		// 系统 DNS 只给了 Fake-IP：局域网路由器的透明代理接管了 DNS，常见于 OpenClash 的 fake-ip 模式
		return "", fmt.Errorf("当前网络的 DNS 被代理接管（Fake-IP），%s 只解析到 %s，不是真实地址；绕开代理的加密 DNS 也没拿到结果（%v）。"+
			"请在路由器代理的 Fake-IP 过滤名单里加入这个域名，或把配置里的 Endpoint 改成 IP", host, strings.Join(ips, ", "), bootstrapErr)
	}
	return "", fmt.Errorf("解析 %s: %w", host, err)
}

func firstNonFakeIP(ips []string) string {
	for _, candidate := range ips {
		ip := net.ParseIP(candidate)
		if ip == nil {
			continue
		}
		if isFakeIP(ip) {
			continue
		}
		return candidate
	}
	return ""
}

func isFakeIP(ip net.IP) bool {
	ip4 := ip.To4()
	if ip4 == nil {
		return false
	}
	_, fakeNet, _ := net.ParseCIDR("198.18.0.0/15")
	return fakeNet.Contains(ip4)
}

// deleteRoute 删除一条路由。
func deleteRoute(r routeEntry) {
	var cmd *exec.Cmd
	if r.gw != "" {
		// 排除路由（via 网关）
		cmd = exec.Command("route", "-n", "delete", "-host", r.cidr, r.gw)
	} else if r.dev != "" {
		// 接口路由
		if strings.Contains(r.cidr, ":") {
			cmd = exec.Command("route", "-n", "delete", "-inet6", r.cidr, "-interface", r.dev)
		} else {
			cmd = exec.Command("route", "-n", "delete", "-net", r.cidr, "-interface", r.dev)
		}
	}
	if cmd != nil {
		_ = cmd.Run()
	}
}

// ipv4Addresses 只留 Address 里的 IPv4 地址。
func ipv4Addresses(addresses string) string {
	var out []string
	for _, address := range strings.Split(addresses, ",") {
		if address = strings.TrimSpace(address); address != "" && !strings.Contains(address, ":") {
			out = append(out, address)
		}
	}
	return strings.Join(out, ", ")
}

// configureInterfaceAddresses 用 ifconfig 设置 TUN 的 IP 地址(需 root)。
func configureInterfaceAddresses(name, addresses string) (bool, error) {
	hasIPv6 := false
	for _, address := range strings.Split(addresses, ",") {
		address = strings.TrimSpace(address)
		if address == "" {
			continue
		}
		if strings.Contains(address, ":") {
			hasIPv6 = true
		}
		if err := configureInterface(name, address); err != nil {
			return hasIPv6, err
		}
	}
	return hasIPv6, nil
}

func configureInterface(name, address string) error {
	ip, mask, err := parseCIDR(address)
	if err != nil {
		return err
	}
	var cmd *exec.Cmd
	if strings.Contains(ip, ":") {
		cmd = exec.Command("ifconfig", name, "inet6", ip, "prefixlen", mask)
	} else {
		cmd = exec.Command("ifconfig", name, "inet", ip, ip, "prefixlen", mask)
	}
	if out, err := cmd.CombinedOutput(); err != nil {
		return fmt.Errorf("ifconfig 失败: %s: %w", strings.TrimSpace(string(out)), err)
	}
	return nil
}

func parseCIDR(cidr string) (ip, mask string, err error) {
	parts := strings.SplitN(cidr, "/", 2)
	if len(parts) != 2 {
		return "", "", fmt.Errorf("无效 CIDR: %s", cidr)
	}
	return parts[0], parts[1], nil
}

func parseDNSServers(raw string) []string {
	var servers []string
	for _, part := range strings.FieldsFunc(raw, func(r rune) bool {
		return r == ',' || r == ' ' || r == '\t' || r == '\n'
	}) {
		server := strings.TrimSpace(part)
		if server == "" {
			continue
		}
		servers = append(servers, server)
	}
	return servers
}

func networkServiceForInterface(iface string) (string, error) {
	out, err := exec.Command("networksetup", "-listallhardwareports").CombinedOutput()
	if err != nil {
		return "", fmt.Errorf("%s: %w", strings.TrimSpace(string(out)), err)
	}
	return parseNetworkServiceForInterface(string(out), iface)
}

func parseNetworkServiceForInterface(output, iface string) (string, error) {
	var currentPort string
	for _, rawLine := range strings.Split(output, "\n") {
		line := strings.TrimSpace(rawLine)
		switch {
		case strings.HasPrefix(line, "Hardware Port:"):
			currentPort = strings.TrimSpace(strings.TrimPrefix(line, "Hardware Port:"))
		case strings.HasPrefix(line, "Device:"):
			device := strings.TrimSpace(strings.TrimPrefix(line, "Device:"))
			if device == iface && currentPort != "" {
				return currentPort, nil
			}
		}
	}
	return "", fmt.Errorf("未找到接口 %s 对应的网络服务", iface)
}

func currentDNSServers(service string) ([]string, error) {
	out, err := exec.Command("networksetup", "-getdnsservers", service).CombinedOutput()
	if err != nil {
		return nil, fmt.Errorf("%s: %w", strings.TrimSpace(string(out)), err)
	}
	return parseCurrentDNSServers(string(out)), nil
}

func parseCurrentDNSServers(output string) []string {
	var servers []string
	for _, rawLine := range strings.Split(output, "\n") {
		line := strings.TrimSpace(rawLine)
		if line == "" {
			continue
		}
		if strings.Contains(line, "There aren't any DNS Servers") || strings.Contains(line, "没有设置 DNS") {
			return nil
		}
		servers = append(servers, line)
	}
	return servers
}

func restoreDNS(snapshot dnsSnapshot) error {
	args := []string{"-setdnsservers", snapshot.Service}
	if len(snapshot.Servers) == 0 {
		args = append(args, "Empty")
	} else {
		args = append(args, snapshot.Servers...)
	}
	if out, err := exec.Command("networksetup", args...).CombinedOutput(); err != nil {
		return fmt.Errorf("%s: %w", strings.TrimSpace(string(out)), err)
	}
	return nil
}

func storeDNSSnapshot(configDir string, snapshot dnsSnapshot) error {
	if err := os.MkdirAll(configDir, 0755); err != nil {
		return err
	}
	data, err := json.Marshal(snapshot)
	if err != nil {
		return err
	}
	return os.WriteFile(dnsSnapshotPath(configDir), data, 0600)
}

func restoreStaleDNS(configDir string) error {
	data, err := os.ReadFile(dnsSnapshotPath(configDir))
	if os.IsNotExist(err) {
		return nil
	}
	if err != nil {
		return err
	}
	var snapshot dnsSnapshot
	if err := json.Unmarshal(data, &snapshot); err != nil {
		return err
	}
	if snapshot.Service == "" {
		_ = removeStoredDNSSnapshot(configDir)
		return nil
	}
	if err := restoreDNS(snapshot); err != nil {
		return err
	}
	return removeStoredDNSSnapshot(configDir)
}

func removeStoredDNSSnapshot(configDir string) error {
	err := os.Remove(dnsSnapshotPath(configDir))
	if os.IsNotExist(err) {
		return nil
	}
	return err
}

func dnsSnapshotPath(configDir string) string {
	return filepath.Join(configDir, ".wgsense-dns-snapshot.json")
}

func stringSlicesEqual(a, b []string) bool {
	if len(a) != len(b) {
		return false
	}
	for i := range a {
		if a[i] != b[i] {
			return false
		}
	}
	return true
}

// --- 覆盖范围与设置（供界面展示与修改） ---

func (m *darwinManager) setInfo(fn func()) {
	m.infoMu.Lock()
	defer m.infoMu.Unlock()
	fn()
}

// SetStateHook 设置隧道建立/拆除后的回调。
func (m *darwinManager) SetStateHook(fn func()) { m.stateHook = fn }

func (m *darwinManager) notifyState() {
	if m.stateHook != nil {
		m.stateHook()
	}
}

// IPv6Settings 返回当前公网 IPv6 设置。
func (m *darwinManager) IPv6Settings() IPv6Settings {
	m.infoMu.Lock()
	defer m.infoMu.Unlock()
	s := m.ipv6Settings
	s.ProbeTargets = append([]string(nil), s.ProbeTargets...)
	return s
}

// SetIPv6Settings 更新设置：模式与探测地址立即生效，地址前缀下次连接生效。
func (m *darwinManager) SetIPv6Settings(s IPv6Settings) error {
	s = s.Normalized()
	if err := s.Validate(); err != nil {
		return err
	}
	m.infoMu.Lock()
	old := m.ipv6Settings
	m.ipv6Settings = s
	sw := m.ipv6
	m.infoMu.Unlock()
	if sw == nil {
		return nil
	}
	if old.Mode != s.Mode {
		sw.setBlock(s.Mode == IPv6ModeBlock)
	} else if !stringSlicesEqual(old.ProbeTargets, s.ProbeTargets) {
		sw.recheck()
	}
	return nil
}

// Endpoints 返回当前隧道实际使用的 WG 服务器地址。
func (m *darwinManager) Endpoints() []string {
	m.infoMu.Lock()
	defer m.infoMu.Unlock()
	return append([]string(nil), m.endpointIPs...)
}

// Coverage 报告隧道接管了什么、哪些不走隧道以及原因。
func (m *darwinManager) Coverage(service string) Coverage {
	m.infoMu.Lock()
	c := Coverage{FullTunnel: m.fullTunnel, DNS: append([]string(nil), m.dnsServers...), DNSService: m.dnsService}
	connected := len(m.endpointIPs) > 0
	for _, ip := range m.endpointIPs {
		reason := "WG 服务器本身，隧道的外层连接必须直连"
		if m.axis != nil {
			reason = "AXIS 服务器的一条路径，隧道的外层连接必须直连"
		}
		c.Bypass = append(c.Bypass, BypassPath{Destination: ip, Via: m.physIface, Reason: reason})
	}
	if m.localNet != "" {
		c.Bypass = append(c.Bypass, BypassPath{Destination: networkOf(m.localNet), Via: m.physIface,
			Reason: "当前局域网（打印机、投屏、网关等），不出外网"})
	}
	addr, derived, sw := m.ipv6Addr, m.ipv6Derived, m.ipv6
	m.infoMu.Unlock()

	if sw != nil {
		c.IPv6 = sw.status()
	} else {
		c.IPv6 = IPv6Status{Mode: m.IPv6Settings().Mode, State: IPv6StateUntouched}
	}
	c.IPv6.Address, c.IPv6.Derived = addr, derived
	if connected && len(c.DNS) == 0 {
		c.Bypass = append(c.Bypass, BypassPath{Destination: "DNS", Via: "系统当前 DNS",
			Reason: "配置未指定 DNS，查询仍发往当前网络的 DNS 服务器"})
	}
	return c
}

// configuredIPv6 返回配置 Address 里的第一个 IPv6 地址。
func configuredIPv6(addresses string) string {
	for _, address := range strings.Split(addresses, ",") {
		if address = strings.TrimSpace(address); strings.Contains(address, ":") {
			return address
		}
	}
	return ""
}

// networkOf 把 192.168.2.23/24 显示成网段 192.168.2.0/24。
func networkOf(cidr string) string {
	if p, err := netip.ParsePrefix(cidr); err == nil {
		return p.Masked().String()
	}
	return cidr
}
