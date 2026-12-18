package policy

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/wgsense/core/internal/gatewayproxy"
	"github.com/wgsense/core/internal/tunnel"
)

// 出口：WireGuard、AXIS、mihomo 三者互斥，同一时刻只有一个能接管流量。
// 本阶段只做手动切换。WireGuard 与 AXIS 都是隧道出口：守护、健康检查、出站拦截按同一套策略跑，
// 只是用的配置不同（AXIS 用配置目录 axis/ 下选用的那份，由 axis-tun 子进程承载，见 tunnel/axis.go）。
//
// 出口选择单独存一个文件：/api/config 是整包同步，旧版 App 不带这个字段，
// 放在 settings.json 里会被悄悄冲回 WireGuard。
const (
	ExitWireGuard = "wireguard"
	// ExitAXIS 是 AXIS 隧道（实验性：线上协议仍可能变化）。
	ExitAXIS   = "axis"
	ExitMihomo = "mihomo"
	// ExitGateway 不是可选的出口，只出现在纯良心跳里：所选出口不在、但网关在做透明代理，
	// 境外流量本来就会被网关接走，纯良照样休眠。
	ExitGateway = "gateway"
)

// GatewayProbe 探测网关代理，由 daemon 注入（gatewayproxy.Prober）。
type GatewayProbe interface {
	Probe() gatewayproxy.Result
	Reset()
}

// SetGatewayProbe 接上网关代理探测；nil 表示不认网关代理（纯良只看所选出口）。
func (e *Engine) SetGatewayProbe(p GatewayProbe) { e.gatewayProbe = p }

// ExitBackend 是 WireGuard 以外的出口（目前只有内置 mihomo）。
type ExitBackend interface {
	// Ready 能否作为出口（如配置还没同步时返回原因）。
	Ready() error
	// Healthy 正在作为出口时是否健康（纯良据此休眠或接管）。
	Healthy() (bool, string)
	Start() error
	Stop() error
}

// ErrExitNotWireGuard 当前出口不是隧道（WireGuard / AXIS）时拒绝手动连接隧道。
var ErrExitNotWireGuard = errors.New("当前出口不是 WireGuard 或 AXIS，先切换出口")

// isTunnelExit 出口由隧道承载（守护策略对它生效）。
func isTunnelExit(exit string) bool { return exit == ExitWireGuard || exit == ExitAXIS }

// tunnelService 当前出口用的隧道服务名：AXIS 用 axis/ 下选用的配置，其余是 WireGuard 的。
func (e *Engine) tunnelService() string {
	if e.exitLocked() == ExitAXIS {
		return tunnel.AXISService
	}
	return e.service
}

func (e *Engine) tunnelTitle() string { return exitName(e.exitLocked()) }

func (e *Engine) CheckAXISUpdate(ctx context.Context) error {
	u, ok := e.tun.(interface{ CheckAXISUpdate(context.Context) error })
	if !ok {
		return errors.New("这份网络服务不支持 AXIS 更新")
	}
	return u.CheckAXISUpdate(ctx)
}

// AXISInfo 报告 AXIS 出口的状态；平台不支持时 ok=false。
func (e *Engine) AXISInfo() (tunnel.AXISInfo, bool) {
	p, ok := e.tun.(tunnel.AXISProvider)
	if !ok {
		return tunnel.AXISInfo{}, false
	}
	return p.AXISInfo(), true
}

// SetAXISDataPath 选用 AXIS 的数据面（kernel / userspace）。axis-tun 不支持运行中改配置：
// AXIS 正连着时立即重连（重启 axis-tun），否则下次连接生效。
func (e *Engine) SetAXISDataPath(mode string) error {
	p, ok := e.tun.(tunnel.AXISProvider)
	if !ok {
		return errors.New("这份网络服务不支持 AXIS 出口")
	}
	return e.changeAXIS(mode, func() string { return p.AXISInfo().DataPath }, p.SetAXISDataPath)
}

func (e *Engine) SetAXISRoute(mode string) error {
	p, ok := e.tun.(interface {
		AXISInfo() tunnel.AXISInfo
		SetAXISRoute(string) error
	})
	if !ok {
		return errors.New("这份网络服务不支持 AXIS 出口")
	}
	return e.changeAXIS(mode, func() string { return p.AXISInfo().Route }, p.SetAXISRoute)
}

func (e *Engine) changeAXIS(mode string, current func() string, apply func(string) error) error {
	e.opMu.Lock()
	defer e.opMu.Unlock()
	if e.shuttingDown {
		return ErrShuttingDown
	}
	if e.serviceMaintenance {
		return ErrServiceMaintenance
	}
	before := current()
	if err := apply(mode); err != nil {
		return err
	}
	if before == mode {
		return nil
	}
	e.Logf("AXIS 数据面: %s → %s", dataPathName(before), dataPathName(mode))
	if e.exitLocked() != ExitAXIS {
		return nil
	}
	if state, _ := e.tun.Status(tunnel.AXISService); state != tunnel.StateConnected {
		return nil
	}
	_ = e.tun.Disconnect(tunnel.AXISService)
	err := e.tun.Connect(tunnel.AXISService)
	if err != nil && before != "" {
		// 新数据面连不上：退回原来的并重连，不让 AXIS 一直断着等守护重试
		e.Logf("AXIS 改用%s失败，退回%s: %v", dataPathName(mode), dataPathName(before), err)
		if rerr := apply(before); rerr == nil {
			_ = e.tun.Disconnect(tunnel.AXISService)
			if cerr := e.tun.Connect(tunnel.AXISService); cerr == nil {
				e.lastAutoUp, e.healthFailures, e.autoFailures, e.nextAutoAttempt = time.Now(), 0, 0, time.Time{}
				return fmt.Errorf("%s连接失败，已退回%s并重新连上: %w", dataPathName(mode), dataPathName(before), err)
			}
		}
	}
	if err != nil {
		e.recordAutoFailure()
		return fmt.Errorf("已改为%s，但重连 AXIS 失败（守护会继续重试）: %w", dataPathName(mode), err)
	}
	e.lastAutoUp, e.healthFailures, e.autoFailures, e.nextAutoAttempt = time.Now(), 0, 0, time.Time{}
	return nil
}

func dataPathName(mode string) string {
	if strings.HasPrefix(mode, "exit:") {
		return "Mesh IPv4"
	}
	switch mode {
	case "home":
		return "Mesh"
	case "exit":
		return "Mesh IPv4"
	case "profile":
		return "AXIS Profile"
	}
	if mode == tunnel.AXISDataPathKernel {
		return "内核态"
	}
	return "用户态"
}

// axisReady 能否切到 AXIS：网络服务带了 axis-tun，且已选用一份完整的 AXIS 配置。
func (e *Engine) axisReady() error {
	p, ok := e.tun.(tunnel.AXISProvider)
	if !ok {
		return errors.New("这份网络服务不支持 AXIS 出口")
	}
	return p.AXISReady()
}

type exitState struct {
	Exit string `json:"exit"`
}

// SetExitStore 设置出口选择的保存位置并读入（daemon 启动时调用）。
func (e *Engine) SetExitStore(path string) {
	e.exitPath = path
	e.exit.Store(ExitWireGuard)
	if data, err := os.ReadFile(path); err == nil {
		var s exitState
		if json.Unmarshal(data, &s) == nil && (s.Exit == ExitMihomo || s.Exit == ExitAXIS) {
			e.exit.Store(s.Exit)
		}
	}
}

// SetMihomoExit 接上内置 mihomo 出口。
func (e *Engine) SetMihomoExit(b ExitBackend) { e.mihomoExit = b }

// Exit 返回当前出口。无锁读取：出站拦截在策略巡检持有 opMu 时也会来问出口，
// 这里若再拿 opMu 就是自己等自己（v42 预览版切换 mihomo 时整个引擎卡死的原因）。
func (e *Engine) Exit() string { return e.exitLocked() }

func (e *Engine) exitLocked() string {
	if v, _ := e.exit.Load().(string); v != "" {
		return v
	}
	return ExitWireGuard
}

// ExitHealth 当前出口是否健康，给纯良的心跳用（每 3 秒）。
// 所选出口不在时再看网关直出：在受信任网关下守护按设计断开隧道，网关的透明代理就是实际出口；
// 网关不受信任时不看网关代理。
// 不拿 opMu：切换出口时引擎正持锁，心跳也必须能算，否则就是自己等自己。
func (e *Engine) ExitHealth() (exit string, online bool, detail string) {
	exit, online, detail = e.selectedExitHealth()
	if e.gatewayProbe == nil {
		return exit, online, detail
	}
	if online {
		e.gatewayProbe.Reset()
		return exit, online, detail
	}
	// 网关直出算出口 = 网关是受信任网关（MAC 对上，是自家路由器）且网关上的代理活着。
	// 只看代理：同样跑 fake-ip 代理的别人家也会被当成安全出口；只看 MAC：自家代理挂了也照样休眠。
	trusted, name := e.gatewayTrusted()
	if !trusted {
		e.gatewayProbe.Reset()
		return exit, online, detail
	}
	if r := e.gatewayProbe.Probe(); r.Online {
		return ExitGateway, true, fmt.Sprintf("%s 不可用（%s）；受信任网关「%s」%s", exitName(exit), detail, name, r.Detail)
	}
	return exit, online, detail
}

// gatewayTrusted 当前网关是否受信任（守护与纯良共用同一个判定）。
func (e *Engine) gatewayTrusted() (bool, string) {
	if r, ok := e.loc.(GatewayReporter); ok {
		v := r.GatewayVerdict()
		return v.Trusted, v.Name
	}
	return e.loc.Trusted(), ""
}

func exitName(exit string) string {
	switch exit {
	case ExitMihomo:
		return "mihomo"
	case ExitAXIS:
		return "AXIS"
	}
	return "WireGuard"
}

func (e *Engine) selectedExitHealth() (exit string, online bool, detail string) {
	exit = e.exitLocked()
	if exit == ExitMihomo {
		if e.mihomoExit == nil {
			return exit, false, "没有内置内核"
		}
		online, detail = e.mihomoExit.Healthy()
		return exit, online, detail
	}
	service := e.tunnelService()
	state, _ := e.tun.Status(service)
	if state != tunnel.StateConnected {
		return exit, false, fmt.Sprintf("%s 未连接", exitName(exit))
	}
	if p, ok := e.tun.(tunnel.CoverageProvider); ok && !p.Coverage(service).FullTunnel {
		return exit, false, "分流配置：境外流量不走隧道"
	}
	if p, ok := e.tun.(tunnel.RuntimeStatsProvider); ok {
		if st, err := p.RuntimeStats(service); err == nil && st.LastHandshakeUnix > 0 {
			age := time.Since(time.Unix(st.LastHandshakeUnix, 0))
			if age > exitHandshakeMaxAge {
				return exit, false, fmt.Sprintf("握手已 %d 秒未更新", int(age.Seconds()))
			}
			return exit, true, fmt.Sprintf("握手 %d 秒前", int(age.Seconds()))
		}
	}
	return exit, false, "等待首次握手"
}

// WireGuard 每 2 分钟左右重新握手一次；超过 3 分钟没有更新就当它掉了。
// AXIS 沿用 WireGuard 的会话时限（REKEY_AFTER_TIME 120 秒），用同一阈值。
const exitHandshakeMaxAge = 180 * time.Second

// SetExit 手动切换出口：先拆旧出口，再起新出口。
// 拆与起之间出站拦截照常生效（隧道已断，物理网卡按无出口的规则放行），不会裸奔。
func (e *Engine) SetExit(exit string) error {
	e.opMu.Lock()
	defer e.opMu.Unlock()
	if e.shuttingDown {
		return ErrShuttingDown
	}
	if e.serviceMaintenance {
		return ErrServiceMaintenance
	}
	switch exit {
	case ExitWireGuard:
	case ExitMihomo:
		if e.mihomoExit == nil {
			return errors.New("这份网络服务没有内置代理内核")
		}
		// 先确认能接管，再拆 WireGuard：不能出现两个出口都没有的切换
		if err := e.mihomoExit.Ready(); err != nil {
			return err
		}
	case ExitAXIS:
		// 先确认能接管，再拆当前出口
		if err := e.axisReady(); err != nil {
			return err
		}
	default:
		return fmt.Errorf("未知出口: %s", exit)
	}
	if exit == e.exitLocked() {
		return nil
	}
	if err := e.saveExit(exit); err != nil {
		return err
	}
	prev := e.exitLocked()
	e.exit.Store(exit)
	e.Logf("切换出口: %s → %s", prev, exit)

	// 先拆旧出口。隧道出口之间（WireGuard ↔ AXIS）也要先拆：同一时刻只有一条隧道。
	if isTunnelExit(prev) {
		prevService := e.service
		if prev == ExitAXIS {
			prevService = tunnel.AXISService
		}
		if state, _ := e.tun.Status(prevService); state != tunnel.StateDisconnected {
			if err := e.tun.Disconnect(prevService); err != nil {
				e.Logf("切换出口时断开 %s 失败: %v", exitName(prev), err)
			}
		}
	}

	switch exit {
	case ExitMihomo:
		// 保留 VPN 意图字段不动：它只在出口是隧道时生效。
		e.syncFirewallNow()
		if err := e.mihomoExit.Start(); err != nil {
			return fmt.Errorf("启动内置代理内核失败: %w", err)
		}
	case ExitWireGuard, ExitAXIS:
		if e.mihomoExit != nil {
			if err := e.mihomoExit.Stop(); err != nil {
				e.Logf("切换出口时停止内置代理内核失败: %v", err)
			}
		}
		// 切到隧道出口即表示要用它；在家且守护开着时仍按设计保持断开。
		// 上一条隧道刚拉起的宽限与退避不适用于新出口，立即连。
		e.lastAutoUp, e.nextAutoAttempt, e.autoFailures = time.Time{}, time.Time{}, 0
		e.cfg.DesiredVPNEnabled = true
		if err := e.saveCurrentConfig(); err != nil {
			return err
		}
		if err := e.pause.Resume(); err != nil {
			return err
		}
		// 出口已经切过来了；连接失败不算切换失败，守护会继续按策略重试。
		if err := e.runOnceLocked(); err != nil {
			e.Logf("已切到 %s，但连接失败（守护会继续重试）: %v", exitName(exit), err)
		}
	}
	return nil
}

func (e *Engine) saveExit(exit string) error {
	if e.exitPath == "" {
		return nil
	}
	if err := os.MkdirAll(filepath.Dir(e.exitPath), 0755); err != nil {
		return err
	}
	data, _ := json.Marshal(exitState{Exit: exit})
	tmp := e.exitPath + ".tmp"
	if err := os.WriteFile(tmp, append(data, '\n'), 0644); err != nil {
		return err
	}
	return os.Rename(tmp, e.exitPath)
}

// enforceExitLocked 出口不是隧道时保证隧道断开，并跳过隧道的自动策略。
// 返回 true 表示已处理，调用方不再继续隧道策略。
// 出口是 AXIS 而跑着的是 WireGuard（或反过来）时，Status 报断开，策略照常连当前出口的隧道，
// 连接前会先拆掉另一条。
func (e *Engine) enforceExitLocked() (bool, error) {
	if isTunnelExit(e.exitLocked()) {
		return false, nil
	}
	for _, service := range []string{e.service, tunnel.AXISService} {
		if state, _ := e.tun.Status(service); state != tunnel.StateDisconnected {
			e.Logf("出口是 %s，断开隧道", e.exitLocked())
			return true, e.tun.Disconnect(service)
		}
	}
	return true, nil
}
