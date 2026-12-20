package tunnel

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/wgsense/core/internal/config"
	"github.com/wgsense/core/internal/engineupdate"
)

// axisStartTimeout：axis-tun 建 utun、开 UAPI 套接字通常在 1 秒内。
const axisStartTimeout = 10 * time.Second

// AXISInfo 报告 AXIS 出口能不能用。
type AXISInfo struct {
	Mesh         *MeshRoster          `json:"mesh,omitempty"`
	Route        string               `json:"route,omitempty"`
	ProfileReady bool                 `json:"profile_ready"`
	Update       *engineupdate.Status `json:"update,omitempty"`
	NeedsPairing bool                 `json:"needs_pairing,omitempty"`
	// Bundled 这份 daemon 带了 axis-tun。
	Bundled bool   `json:"bundled"`
	Version string `json:"version,omitempty"`
	// Profiles 是配置目录里按内容识别为 AXIS 的配置名（不含 default）；Active 是当前选用的那份（按内容对上）。
	// 选用的 AXIS 配置复制在 axis/default.conf，与 WireGuard 的 default.conf 互不影响。
	Profiles []string `json:"profiles"`
	Active   string   `json:"active,omitempty"`
	// Configured 已选用一份 AXIS 配置（axis/default.conf 存在）。
	Configured bool `json:"configured"`
	// DataPath 选用的数据面：kernel（内核扩展）或 userspace（用户态后备），下次连接生效（连着时立即重连）。
	DataPath string `json:"data_path"`
	// KernelAvailable 内核态可选；不可选时 KernelNote 说明原因。
	KernelAvailable bool   `json:"kernel_available"`
	KernelNote      string `json:"kernel_note,omitempty"`
}

// AXISSettings 是 AXIS 出口的设置，单独持久化（与 tunnel-ipv6.json 并列）。
type AXISSettings struct {
	Route    string `json:"route,omitempty"`
	DataPath string `json:"data_path"`
}

// AXISProvider 由支持 AXIS 出口的平台实现。
type AXISProvider interface {
	AXISInfo() AXISInfo
	// AXISReady 能否切到 AXIS 出口，不能时返回原因。
	AXISReady() error
	// SetAXISDataPath 选用数据面（kernel / userspace）并保存。
	SetAXISDataPath(mode string) error
}

// SetAXISSettingsPath 设置 AXIS 设置的保存位置并读入（daemon 启动时调用）。默认用户态后备。
func (m *darwinManager) SetAXISSettingsPath(path string) {
	s := AXISSettings{DataPath: AXISDataPathUserspace}
	if data, err := os.ReadFile(path); err == nil {
		var saved AXISSettings
		if json.Unmarshal(data, &saved) == nil {
			if saved.DataPath == AXISDataPathKernel {
				s.DataPath = saved.DataPath
			}
			if saved.Route == "profile" || saved.Route == "home" || saved.Route == "exit" || strings.HasPrefix(saved.Route, "exit:") {
				s.Route = saved.Route
			}
		}
	}
	m.infoMu.Lock()
	m.axisSettingsPath, m.axisSettings = path, s
	m.infoMu.Unlock()
}

func (m *darwinManager) axisDataPath() string {
	m.infoMu.Lock()
	defer m.infoMu.Unlock()
	if m.axisSettings.DataPath == AXISDataPathKernel {
		return AXISDataPathKernel
	}
	return AXISDataPathUserspace
}

func (m *darwinManager) SetAXISDataPath(mode string) error {
	switch mode {
	case AXISDataPathUserspace:
	case AXISDataPathKernel:
		if ok, note := axisKernelAvailable(); !ok {
			return errors.New(note)
		}
	default:
		return fmt.Errorf("未知的 AXIS 数据面: %s", mode)
	}
	return m.saveAXISSettings(func(s *AXISSettings) { s.DataPath = mode })
}

func (m *darwinManager) saveAXISSettings(change func(*AXISSettings)) error {
	m.infoMu.Lock()
	defer m.infoMu.Unlock()
	next := m.axisSettings
	change(&next)
	if path := m.axisSettingsPath; path != "" {
		data, _ := json.Marshal(next)
		if err := os.MkdirAll(filepath.Dir(path), 0755); err != nil {
			return err
		}
		if err := writePrivateFile(path, append(data, '\n')); err != nil {
			return err
		}
	}
	m.axisSettings = next
	return nil
}

// axisKernelMinVersion：协议与驱动接口均为 247 的首个版本。
const axisKernelMinVersion = 8

var kextCheck struct {
	sync.Mutex
	at     time.Time
	loaded bool
}

// axisKernelAvailable 内核态能不能用：内置的 axis-tun 够新，且 AXIS 内核扩展已加载
// （临时签名，需要降低安全性、关闭 SIP 才能加载，见 AXIS 的 platform/macos/kext）。
func axisKernelAvailable() (bool, string) {
	if v := axisVersionNumber(axisEmbeddedVersion()); v < axisKernelMinVersion {
		return false, fmt.Sprintf("内置的 axis-tun 不支持内核态（需要 AXIS v%d 或更新）", axisKernelMinVersion)
	}
	kextCheck.Lock()
	defer kextCheck.Unlock()
	if time.Since(kextCheck.at) > 10*time.Second {
		ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
		out, _ := exec.CommandContext(ctx, "/usr/bin/kmutil", "showloaded", "--list-only", "--bundle-identifier", "org.axis.kext").Output()
		cancel()
		kextCheck.loaded, kextCheck.at = strings.Contains(string(out), "org.axis.kext"), time.Now()
	}
	if !kextCheck.loaded {
		return false, "AXIS 内核扩展尚未加载"
	}
	return true, ""
}

// Loading is a connection action. Reading status must never load a driver.
func ensureMeshKernel() error {
	if ok, _ := axisKernelAvailable(); ok {
		return nil
	}
	ctx, cancel := context.WithTimeout(context.Background(), axisStartTimeout)
	defer cancel()
	if err := exec.CommandContext(ctx, "/usr/bin/kmutil", "load", "-p", "/Library/Extensions/axis.kext").Run(); err != nil {
		return errors.New("无法加载 AXIS 内核扩展，请检查系统设置中的扩展批准和重启提示")
	}
	kextCheck.Lock()
	kextCheck.at = time.Time{}
	kextCheck.Unlock()
	if ok, note := axisKernelAvailable(); !ok {
		return errors.New(note)
	}
	return nil
}

func axisVersionNumber(v string) int {
	n, _ := strconv.Atoi(strings.TrimPrefix(strings.TrimSpace(v), "v"))
	return n
}

func (m *darwinManager) axisProfileDir() string { return filepath.Join(m.configDir, AXISProfileDir) }

func (m *darwinManager) AXISInfo() AXISInfo {
	info := AXISInfo{Bundled: len(axisEmbedded()) > 0, Version: axisEmbeddedVersion(), Profiles: []string{}, DataPath: m.axisDataPath()}
	if m.updates != nil {
		s := m.updates.Status()
		info.Update = &s
		info.Version = s.Current
	}
	info.KernelAvailable, info.KernelNote = axisKernelAvailable()
	active, err := os.ReadFile(filepath.Join(m.axisProfileDir(), "default.conf"))
	info.Configured = err == nil
	info.NeedsPairing = info.Configured && config.ValidateAXISContent(string(active)) != nil
	entries, _ := os.ReadDir(m.configDir)
	for _, e := range entries {
		name, ok := strings.CutSuffix(e.Name(), ".conf")
		if e.IsDir() || !ok || name == "default" {
			continue
		}
		data, err := os.ReadFile(filepath.Join(m.configDir, e.Name()))
		if err != nil || config.ValidateAXISContent(string(data)) != nil {
			continue
		}
		info.Profiles = append(info.Profiles, name)
		if info.Configured && info.Active == "" && bytes.Equal(data, active) {
			info.Active = name
		}
	}
	info.ProfileReady = info.Configured && !info.NeedsPairing
	info.Mesh = m.meshRoster()
	m.infoMu.Lock()
	info.Route = m.axisSettings.Route
	m.infoMu.Unlock()
	if info.Route == "" || (info.Route == "profile" && !info.ProfileReady) {
		info.Route = "profile"
		if info.Mesh != nil && !info.ProfileReady {
			info.Route = "home"
		}
	}
	if info.Route != "profile" {
		_, info.Configured = info.Mesh.selection(info.Route)
		info.NeedsPairing = false
	}
	return info
}

func (m *darwinManager) AXISReady() error {
	if len(axisEmbedded()) == 0 {
		return errors.New("这份网络服务没有内置 axis-tun")
	}
	if i := m.AXISInfo(); i.Route != "profile" {
		if !i.Configured {
			return errMesh
		}
		return nil
	}
	_, _, _, err := m.loadAXISProfile(AXISService)
	return err
}

func (m *darwinManager) loadAXISProfile(service string) (string, *config.Profile, axisProfile, error) {
	name := strings.TrimPrefix(service, AXISProfileDir+"/")
	path := filepath.Join(m.axisProfileDir(), name+".conf")
	raw, err := os.ReadFile(path)
	if errors.Is(err, os.ErrNotExist) {
		return "", nil, axisProfile{}, errors.New("还没有选用 AXIS 配置：请在配置页导入并切换到一份 AXIS 配置")
	}
	if err != nil {
		return "", nil, axisProfile{}, fmt.Errorf("读取 AXIS 配置: %w", err)
	}
	if DetectProfileKind(string(raw)) != ProfileKindAXIS {
		return "", nil, axisProfile{}, errors.New("请在配置页导入已配对的 AXIS 配置")
	}
	profile, err := config.Parse(bytes.NewReader(raw), name)
	if err != nil {
		return "", nil, axisProfile{}, fmt.Errorf("解析 AXIS 配置: %w", err)
	}
	ap := parseAXISProfile(string(raw))
	if err := checkAXISProfile(profile, ap); err != nil {
		return "", nil, axisProfile{}, fmt.Errorf("AXIS 配置: %w", err)
	}
	return path, profile, ap, nil
}

// connectAXIS 读 axis/ 下的配置，用 axis-tun 建隧道。
func (m *darwinManager) connectAXIS(service string) error {
	if len(axisEmbedded()) == 0 {
		return errors.New("这份网络服务没有内置 axis-tun，不能连接 AXIS")
	}
	if i := m.AXISInfo(); i.Route != "profile" {
		if !i.Configured {
			return errMesh
		}
		return m.connectMesh(i)
	}
	_, profile, ap, err := m.loadAXISProfile(service)
	if err != nil {
		return err
	}
	if err := m.ensureNoForeignAXIS(); err != nil {
		return err
	}
	return m.connectProfile(profile, ap)
}

// ensureNoForeignAXIS 别处已有 axis-tun 在跑（如自己装的 launchd 服务）时拒绝连接：
// 它多半用着同一把密钥和同样的隧道地址，两个一起跑会互相顶掉会话、抢路由。
func (m *darwinManager) ensureNoForeignAXIS() error {
	out, err := exec.Command("/bin/ps", "-axww", "-o", "pid=,args=").Output()
	if err != nil {
		return nil // 查不了就不拦，连接本身会暴露问题
	}
	skip := map[int]bool{os.Getpid(): true}
	if m.axis != nil {
		skip[m.axis.pid()] = true
	}
	found := foreignAXISTunnels(string(out), skip)
	if len(found) == 0 {
		return nil
	}
	return fmt.Errorf("检测到另一个 axis-tun 正在运行：%s。它会和 Xtrim 的 AXIS 抢同一条隧道，请先停掉它"+
		"（launchd 服务可用 sudo launchctl bootout system/<服务名>），再连接 AXIS", strings.Join(found, "；"))
}

// routeAXISEndpoints 解析每条路径的地址并加直连排除路由；返回替换成 IP 的路径，
// 交给 axis-tun 时不再解析域名（避免解析到代理的 Fake-IP，或解析结果绕过排除路由）。
func (m *darwinManager) routeAXISEndpoints(ap axisProfile, gw string) ([][]string, error) {
	out := make([][]string, len(ap.Endpoints))
	var ips []string
	seen := map[string]bool{}
	for i, eps := range ap.Endpoints {
		for _, ep := range eps {
			host, port, err := net.SplitHostPort(ep)
			if err != nil {
				return nil, fmt.Errorf("AXIS 路径 %s 不是 host:port: %w", ep, err)
			}
			ip, err := resolveEndpoint(ep)
			if err != nil {
				return nil, fmt.Errorf("解析 AXIS 路径 %s: %w", ep, err)
			}
			m.logf("AXIS 路径 %s → %s", host, ip)
			out[i] = append(out[i], net.JoinHostPort(ip, port))
			if seen[ip] {
				continue
			}
			seen[ip] = true
			if strings.Contains(ip, ":") {
				// 物理网关是 IPv4 的，IPv6 路径不加排除路由：全局隧道的 IPv6 由 ipv6Switch 接管，
				// 这条路径在隧道起来后可能走不通，AXIS 会切到其他路径。
				m.logf("AXIS 路径 %s 是 IPv6，未加直连排除路由", ip)
				continue
			}
			if err := m.addExclusionRoute(ip, gw); err != nil {
				return nil, fmt.Errorf("AXIS 路径排除路由 %s: %w", ip, err)
			}
			ips = append(ips, ip)
		}
	}
	m.setInfo(func() { m.endpointIPs = ips })
	return out, nil
}

// startAXIS 释放 axis-tun、写配置（0600，含私钥）、起子进程，并记下 pid 供下次启动清理残留。
func (m *darwinManager) startAXIS(profile *config.Profile, ap axisProfile, endpoints [][]string) error {

	conf := m.axisConfPath()
	dataPath := m.axisDataPath()
	if dataPath == AXISDataPathKernel {
		if ok, note := axisKernelAvailable(); !ok {
			return fmt.Errorf("AXIS 设为内核态，但%s；可在 AXIS 页改回用户态", note)
		}
	}
	if err := writePrivateFile(conf, []byte(buildAXISConf(profile, ap, endpoints, dataPath))); err != nil {
		return fmt.Errorf("写 AXIS 配置: %w", err)
	}
	launch := func(version string, data []byte) error {
		bin, err := m.installAXISBinary(data)
		if err != nil {
			return err
		}
		m.logf("启动 AXIS（%s，%d 个 peer，%s）", version, len(profile.Peers), map[string]string{
			AXISDataPathKernel: "内核态", AXISDataPathUserspace: "用户态"}[dataPath])
		proc, err := startAXIS(bin, conf, AXISUAPIDir, axisStartTimeout, m.logf)
		if err != nil {
			return err
		}
		ipc, err := proc.uapiGet()
		if err != nil || parseUAPIStats(ipc).ProtocolVersion != 247 {
			proc.stop(5 * time.Second)
			return errors.New("AXIS 状态检查失败，请确认引擎和驱动都支持协议 247")
		}
		m.axis = proc
		m.axisKernel = dataPath == AXISDataPathKernel
		m.tunName = proc.iface
		_ = os.WriteFile(m.axisPidPath(), []byte(strconv.Itoa(proc.pid())+"\n"), 0644)
		return nil
	}
	if m.updates != nil {
		return m.updates.Start(axisEmbedded(), launch)
	}
	return launch(axisEmbeddedVersion(), axisEmbedded())
}

func (m *darwinManager) StartAXISUpdates(ctx context.Context) {
	if len(axisEmbedded()) == 0 {
		return
	}
	m.updates = engineupdate.New(m.axisDir, axisEmbeddedVersion())
	go func() {
		ticker := time.NewTicker(24 * time.Hour)
		defer ticker.Stop()
		for {
			m.updates.Check(ctx)
			select {
			case <-ctx.Done():
				return
			case <-ticker.C:
			}
		}
	}()
}

func (m *darwinManager) CheckAXISUpdate(ctx context.Context) error {
	if m.updates == nil {
		return errors.New("请先更新网络服务")
	}
	m.updates.Check(ctx)
	return nil
}

// installAXISBinary 只在内容不同时重写。目录在 root 服务下是 root 专属的，
// 只安装内置版本或 AXIS 签名验证通过的版本。
func (m *darwinManager) installAXISBinary(data []byte) (string, error) {
	return installTool(m.axisDir, "axis-tun", data)
}

func installTool(dir, name string, data []byte) (string, error) {
	if len(data) == 0 {
		return "", errors.New("这份网络服务没有内置 axis-tun")
	}
	if err := os.MkdirAll(dir, 0755); err != nil {
		return "", err
	}
	path := filepath.Join(dir, name)
	want := sha256.Sum256(data)
	if cur, err := os.ReadFile(path); err == nil && sha256.Sum256(cur) == want {
		return path, nil
	}
	f, err := os.CreateTemp(dir, ".axis-tun-")
	if err != nil {
		return "", err
	}
	tmp := f.Name()
	defer os.Remove(tmp)
	_, err = f.Write(data)
	if err == nil {
		err = f.Chmod(0755)
	}
	if closeErr := f.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		return "", err
	}
	return path, os.Rename(tmp, path)
}

func writePrivateFile(path string, data []byte) error {
	if err := os.MkdirAll(filepath.Dir(path), 0755); err != nil {
		return err
	}
	f, err := os.CreateTemp(filepath.Dir(path), ".profile-")
	if err != nil {
		return err
	}
	tmp := f.Name()
	defer os.Remove(tmp)
	if _, err := f.Write(data); err != nil {
		f.Close()
		return err
	}
	if err := f.Close(); err != nil {
		return err
	}
	return os.Rename(tmp, path)
}
