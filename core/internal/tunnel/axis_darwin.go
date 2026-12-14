package tunnel

import (
	"bytes"
	"crypto/sha256"
	"errors"
	"fmt"
	"net"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"time"

	"github.com/wgsense/core/internal/config"
)

// axisStartTimeout：axis-tun 建 utun、开 UAPI 套接字通常在 1 秒内。
const axisStartTimeout = 10 * time.Second

// AXISInfo 报告 AXIS 出口能不能用。
type AXISInfo struct {
	// Bundled 这份 daemon 带了 axis-tun。
	Bundled bool   `json:"bundled"`
	Version string `json:"version,omitempty"`
	// Profiles 是配置目录里按内容识别为 AXIS 的配置名（不含 default）；Active 是当前选用的那份（按内容对上）。
	// 选用的 AXIS 配置复制在 axis/default.conf，与 WireGuard 的 default.conf 互不影响。
	Profiles []string `json:"profiles"`
	Active   string   `json:"active,omitempty"`
	// Configured 已选用一份 AXIS 配置（axis/default.conf 存在）。
	Configured bool `json:"configured"`
}

// AXISProvider 由支持 AXIS 出口的平台实现。
type AXISProvider interface {
	AXISInfo() AXISInfo
	// AXISReady 能否切到 AXIS 出口，不能时返回原因。
	AXISReady() error
}

func (m *darwinManager) axisProfileDir() string { return filepath.Join(m.configDir, AXISProfileDir) }

func (m *darwinManager) AXISInfo() AXISInfo {
	info := AXISInfo{Bundled: len(axisEmbedded()) > 0, Version: axisEmbeddedVersion(), Profiles: []string{}}
	active, err := os.ReadFile(filepath.Join(m.axisProfileDir(), "default.conf"))
	info.Configured = err == nil
	entries, _ := os.ReadDir(m.configDir)
	for _, e := range entries {
		name, ok := strings.CutSuffix(e.Name(), ".conf")
		if e.IsDir() || !ok || name == "default" {
			continue
		}
		data, err := os.ReadFile(filepath.Join(m.configDir, e.Name()))
		if err != nil || DetectProfileKind(string(data)) != ProfileKindAXIS {
			continue
		}
		info.Profiles = append(info.Profiles, name)
		if info.Configured && info.Active == "" && bytes.Equal(data, active) {
			info.Active = name
		}
	}
	return info
}

func (m *darwinManager) AXISReady() error {
	if len(axisEmbedded()) == 0 {
		return errors.New("这份网络服务没有内置 axis-tun")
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
		return "", nil, axisProfile{}, errors.New("选用的 AXIS 配置其实是 WireGuard 配置：请在配置页选用一份 AXIS 配置")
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
	_, profile, ap, err := m.loadAXISProfile(service)
	if err != nil {
		return err
	}
	if err := m.ensureNoForeignAXIS(); err != nil {
		return err
	}
	return m.connectProfile(profile, &ap)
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
	bin, err := m.installAXISBinary()
	if err != nil {
		return fmt.Errorf("释放 axis-tun: %w", err)
	}
	conf := m.axisConfPath()
	if err := writePrivateFile(conf, []byte(buildAXISConf(profile, ap, endpoints))); err != nil {
		return fmt.Errorf("写 AXIS 配置: %w", err)
	}
	m.logf("启动 AXIS（%s，%d 个 peer）", axisEmbeddedVersion(), len(profile.Peers))
	proc, err := startAXIS(bin, conf, AXISUAPIDir, axisStartTimeout, m.logf)
	if err != nil {
		return err
	}
	m.axis = proc
	m.tunName = proc.iface
	_ = os.WriteFile(m.axisPidPath(), []byte(strconv.Itoa(proc.pid())+"\n"), 0644)
	return nil
}

// installAXISBinary 只在内容不同时重写。目录在 root 服务下是 root 专属的，
// root 执行的永远是这份 daemon 自带的副本。
func (m *darwinManager) installAXISBinary() (string, error) {
	data := axisEmbedded()
	if len(data) == 0 {
		return "", errors.New("这份网络服务没有内置 axis-tun")
	}
	if err := os.MkdirAll(m.axisDir, 0755); err != nil {
		return "", err
	}
	path := filepath.Join(m.axisDir, "axis-tun")
	want := sha256.Sum256(data)
	if cur, err := os.ReadFile(path); err == nil && sha256.Sum256(cur) == want {
		return path, nil
	}
	tmp := path + ".tmp"
	if err := os.WriteFile(tmp, data, 0755); err != nil {
		return "", err
	}
	return path, os.Rename(tmp, path)
}

func writePrivateFile(path string, data []byte) error {
	if err := os.MkdirAll(filepath.Dir(path), 0755); err != nil {
		return err
	}
	tmp := path + ".tmp"
	_ = os.Remove(tmp)
	f, err := os.OpenFile(tmp, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
	if err != nil {
		return err
	}
	if _, err := f.Write(data); err != nil {
		f.Close()
		return err
	}
	if err := f.Close(); err != nil {
		return err
	}
	return os.Rename(tmp, path)
}
