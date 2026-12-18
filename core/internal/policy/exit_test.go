package policy

import (
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/wgsense/core/internal/config"
	"github.com/wgsense/core/internal/gatewayproxy"
	"github.com/wgsense/core/internal/tunnel"
)

type fakeExit struct {
	running  bool
	notReady error
}

func (f *fakeExit) Ready() error { return f.notReady }
func (f *fakeExit) Healthy() (bool, string) {
	if f.running {
		return true, "内核运行中"
	}
	return false, "内核未运行"
}
func (f *fakeExit) Start() error { f.running = true; return nil }
func (f *fakeExit) Stop() error  { f.running = false; return nil }

func newExitEngine(t *testing.T, trusted bool) (*Engine, *mockTunnel, *fakeExit, string) {
	t.Helper()
	cfg := config.Default()
	cfg.DesiredGuardEnabled = true
	tun := &mockTunnel{state: tunnel.StateConnected}
	e := New(cfg, mockLocation{trusted: trusted}, tun, mockHealth{connected: true}, &mockPause{})
	path := filepath.Join(t.TempDir(), "exit.json")
	e.SetExitStore(path)
	e.exit.Store(ExitAXIS)
	ex := &fakeExit{}
	e.SetMihomoExit(ex)
	return e, tun, ex, path
}

func TestSwitchToMihomoTearsDownAXIS(t *testing.T) {
	e, tun, ex, _ := newExitEngine(t, false)
	if err := e.SetExit(ExitMihomo); err != nil {
		t.Fatal(err)
	}
	if tun.state != tunnel.StateDisconnected || !ex.running {
		t.Fatalf("want AXIS down + mihomo up, got state=%s mihomo=%v", tun.state, ex.running)
	}
	if e.Status().Exit != ExitMihomo {
		t.Fatal("status should report mihomo exit")
	}
}

func TestPolicyKeepsAXISDownWhileMihomoIsExit(t *testing.T) {
	e, tun, _, _ := newExitEngine(t, false)
	if err := e.SetExit(ExitMihomo); err != nil {
		t.Fatal(err)
	}
	tun.state = tunnel.StateConnected // 有人绕过引擎把隧道拉起来
	if err := e.RunOnce(); err != nil {
		t.Fatal(err)
	}
	if tun.state != tunnel.StateDisconnected {
		t.Fatal("policy must tear AXIS down while mihomo is the exit")
	}
	if err := e.RunOnce(); err != nil || tun.state != tunnel.StateDisconnected {
		t.Fatal("guard must not auto-connect AXIS while mihomo is the exit")
	}
	if err := e.Connect(); !errors.Is(err, ErrExitNotAXIS) {
		t.Fatalf("manual AXIS connect must be refused, got %v", err)
	}
}

func TestSwitchBackToAXISStopsMihomoAndConnects(t *testing.T) {
	e, tun, ex, _ := newExitEngine(t, false)
	_ = e.SetExit(ExitMihomo)
	if err := e.SetExit(ExitAXIS); err != nil {
		t.Fatal(err)
	}
	if ex.running || tun.state != tunnel.StateConnected {
		t.Fatalf("want mihomo down + AXIS up, got mihomo=%v state=%s", ex.running, tun.state)
	}
}

func TestSwitchBackAtHomeRespectsGuard(t *testing.T) {
	e, tun, ex, _ := newExitEngine(t, true)
	tun.state = tunnel.StateDisconnected
	_ = e.SetExit(ExitMihomo)
	if err := e.SetExit(ExitAXIS); err != nil {
		t.Fatal(err)
	}
	if ex.running || tun.state != tunnel.StateDisconnected {
		t.Fatal("at home with guard on, AXIS stays down by design")
	}
}

func TestExitPersistsAcrossRestart(t *testing.T) {
	e, _, _, path := newExitEngine(t, false)
	_ = e.SetExit(ExitMihomo)
	again := New(config.Default(), mockLocation{}, &mockTunnel{}, mockHealth{}, &mockPause{})
	again.SetExitStore(path)
	if again.Exit() != ExitMihomo {
		t.Fatal("exit choice not persisted")
	}
}

func TestUnknownExitRejected(t *testing.T) {
	e, _, _, _ := newExitEngine(t, false)
	if e.SetExit("tailscale") == nil || e.SetExit("x") == nil {
		t.Fatal("unknown exits (Tailscale was removed) must be rejected")
	}
	if e.Exit() != ExitAXIS {
		t.Fatal("rejected switch must not change the exit")
	}
}

// twoTunnels 模拟 darwinManager：同一时刻只有一条隧道，问另一种算断开。
type twoTunnels struct {
	mockTunnel
	up         string // 在跑的服务名，空 = 没有
	axisErr    error
	connected  []string
	dataPath   string
	failKernel bool // 内核态连不上（如内核扩展的网卡不支持某项设置）
}

func (m *twoTunnels) Connect(s string) error {
	if m.connectErr != nil {
		return m.connectErr
	}
	if m.failKernel && s == tunnel.AXISService && m.dataPath == tunnel.AXISDataPathKernel {
		return errors.New("ifconfig: no such interface")
	}
	m.up = s
	m.connected = append(m.connected, s)
	return nil
}
func (m *twoTunnels) Disconnect(string) error { m.up = ""; return nil }
func (m *twoTunnels) Status(s string) (tunnel.State, error) {
	if m.up != "" && m.up == s {
		return tunnel.StateConnected, nil
	}
	return tunnel.StateDisconnected, nil
}
func (m *twoTunnels) AXISInfo() tunnel.AXISInfo {
	return tunnel.AXISInfo{Bundled: true, DataPath: m.dataPath}
}
func (m *twoTunnels) AXISReady() error                  { return m.axisErr }
func (m *twoTunnels) SetAXISDataPath(mode string) error { m.dataPath = mode; return nil }

func newAXISEngine(t *testing.T) (*Engine, *twoTunnels, *fakeExit, string) {
	t.Helper()
	cfg := config.Default()
	cfg.DesiredGuardEnabled = true
	tun := &twoTunnels{}
	e := New(cfg, mockLocation{trusted: false}, tun, mockHealth{connected: true}, &mockPause{})
	e.SetService("default")
	path := filepath.Join(t.TempDir(), "exit.json")
	e.SetExitStore(path)
	ex := &fakeExit{}
	e.SetMihomoExit(ex)
	return e, tun, ex, path
}

func TestSwitchToAXISFromIdle(t *testing.T) {
	e, tun, _, path := newAXISEngine(t)
	if err := e.SetExit(ExitAXIS); err != nil {
		t.Fatal(err)
	}
	if tun.up != tunnel.AXISService {
		t.Fatalf("want AXIS tunnel up, got %q", tun.up)
	}
	if e.Status().Exit != ExitAXIS || e.Status().State != string(tunnel.StateConnected) {
		t.Fatalf("status = %+v", e.Status())
	}
	again := New(config.Default(), mockLocation{}, &mockTunnel{}, mockHealth{}, &mockPause{})
	again.SetExitStore(path)
	if again.Exit() != ExitAXIS {
		t.Fatal("AXIS exit not persisted")
	}
}

func TestAXISNotReadyKeepsIdle(t *testing.T) {
	e, tun, _, _ := newAXISEngine(t)
	tun.axisErr = errors.New("还没有选用 AXIS 配置")
	if e.SetExit(ExitAXIS) == nil {
		t.Fatal("must refuse when AXIS is not ready")
	}
	if e.Exit() != ExitNone || tun.up != "" {
		t.Fatal("unavailable AXIS must leave the engine idle")
	}
}

func TestLegacySelectionIdle(t *testing.T) {
	e, tun, ex, path := newExitEngine(t, false)
	for _, raw := range []string{"", "{}", "{\"exit\":\"wireguard\"}"} {
		if err := os.WriteFile(path, []byte(raw), 0600); err != nil {
			t.Fatal(err)
		}
		e.SetExitStore(path)
		if e.Exit() != ExitNone || e.SetExit("wireguard") == nil || e.Connect() == nil || e.RunOnce() != nil || tun.state != tunnel.StateDisconnected || ex.running {
			t.Fatal("legacy selection must stay idle")
		}
		if data, _ := os.ReadFile(path); string(data) != raw {
			t.Fatal("changed old exit")
		}
	}
}
func (m *mockTunnel) AXISInfo() tunnel.AXISInfo    { return tunnel.AXISInfo{Bundled: true} }
func (m *mockTunnel) AXISReady() error             { return nil }
func (m *mockTunnel) SetAXISDataPath(string) error { return nil }
func TestGuardDrivesAXIS(t *testing.T) {
	e, tun, _, _ := newAXISEngine(t)
	_ = e.SetExit(ExitAXIS)
	tun.up = ""                // 模拟隧道断开
	e.lastAutoUp = time.Time{} // 过了刚拉起的宽限期
	if err := e.RunOnce(); err != nil {
		t.Fatal(err)
	}
	if tun.up != tunnel.AXISService {
		t.Fatalf("policy must bring the AXIS tunnel back, got %q", tun.up)
	}
	tun.up = "" // axis-tun 崩溃：Status 报断开，守护重连
	e.lastAutoUp = time.Time{}
	if err := e.RunOnce(); err != nil {
		t.Fatal(err)
	}
	if tun.up != tunnel.AXISService {
		t.Fatal("guard must reconnect AXIS after a crash")
	}
	if err := e.Connect(); err != nil {
		t.Fatalf("manual connect must work on the AXIS exit, got %v", err)
	}
}

func TestSwitchFromAXISToMihomoAndBack(t *testing.T) {
	e, tun, ex, _ := newAXISEngine(t)
	_ = e.SetExit(ExitAXIS)
	if err := e.SetExit(ExitMihomo); err != nil {
		t.Fatal(err)
	}
	if tun.up != "" || !ex.running {
		t.Fatalf("want AXIS down + mihomo up, got up=%q mihomo=%v", tun.up, ex.running)
	}
	tun.up = tunnel.AXISService // 残留的 AXIS 也要被拆
	_ = e.RunOnce()
	if tun.up != "" {
		t.Fatal("policy must tear a leftover AXIS tunnel down while mihomo is the exit")
	}
	if err := e.SetExit(ExitAXIS); err != nil {
		t.Fatal(err)
	}
	if tun.up != tunnel.AXISService || ex.running {
		t.Fatalf("want AXIS up + mihomo down, got up=%q mihomo=%v", tun.up, ex.running)
	}
}

func TestAXISExitHealthNamesAXIS(t *testing.T) {
	e, tun, _, _ := newAXISEngine(t)
	_ = e.SetExit(ExitAXIS)
	tun.up = ""
	exit, online, detail := e.ExitHealth()
	if exit != ExitAXIS || online || detail != "AXIS 未连接" {
		t.Fatalf("got %s %v %q", exit, online, detail)
	}
}

func TestMihomoNotReadyKeepsAXIS(t *testing.T) {
	e, tun, ex, _ := newExitEngine(t, false)
	ex.notReady = errors.New("还没有同步配置")
	if e.SetExit(ExitMihomo) == nil {
		t.Fatal("must refuse when mihomo is not ready")
	}
	if e.Exit() != ExitAXIS || tun.state != tunnel.StateConnected || ex.running {
		t.Fatal("AXIS must stay up when the switch is refused")
	}
}

func TestMihomoExitRequiresKernel(t *testing.T) {
	e := New(config.Default(), mockLocation{}, &mockTunnel{}, mockHealth{}, &mockPause{})
	e.SetExitStore(filepath.Join(t.TempDir(), "exit.json"))
	if e.SetExit(ExitMihomo) == nil {
		t.Fatal("must refuse mihomo exit without a bundled kernel")
	}
}

func TestSwitchToAXISSucceedsEvenIfConnectFails(t *testing.T) {
	e, tun, ex, _ := newExitEngine(t, false)
	_ = e.SetExit(ExitMihomo)
	tun.connectErr = errors.New("no profile")
	if err := e.SetExit(ExitAXIS); err != nil {
		t.Fatalf("switch itself must succeed, got %v", err)
	}
	if e.Exit() != ExitAXIS || ex.running {
		t.Fatal("exit should be AXIS with mihomo stopped")
	}
}

// 回归：出站拦截在策略巡检持有 opMu 时回调 Exit()，不能死锁。
func TestExitReadableWhileEngineLocked(t *testing.T) {
	e, _, _, _ := newExitEngine(t, false)
	done := make(chan string, 1)
	e.opMu.Lock()
	go func() { done <- e.Exit() }()
	select {
	case got := <-done:
		if got != ExitAXIS {
			t.Fatalf("got %s", got)
		}
	case <-time.After(2 * time.Second):
		e.opMu.Unlock()
		t.Fatal("Exit() blocked on opMu: deadlock with firewall sync during policy ticks")
	}
	e.opMu.Unlock()
}

func TestExitHealthFollowsExit(t *testing.T) {
	e, tun, ex, _ := newExitEngine(t, false)
	if exit, online, _ := e.ExitHealth(); exit != ExitAXIS || online {
		t.Fatalf("mock tunnel has no handshake data: want offline wireguard, got %s %v", exit, online)
	}
	_ = e.SetExit(ExitMihomo)
	if exit, online, _ := e.ExitHealth(); exit != ExitMihomo || !online {
		t.Fatalf("running kernel must count as online, got %s %v", exit, online)
	}
	ex.running = false
	if _, online, _ := e.ExitHealth(); online {
		t.Fatal("stopped kernel must count as offline")
	}
	_ = tun
}

// 回归：切换出口时引擎持锁，心跳仍要能算出口健康。
func TestExitHealthWhileEngineLocked(t *testing.T) {
	e, _, _, _ := newExitEngine(t, false)
	done := make(chan struct{})
	e.opMu.Lock()
	go func() { e.ExitHealth(); close(done) }()
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		e.opMu.Unlock()
		t.Fatal("ExitHealth blocked on opMu")
	}
	e.opMu.Unlock()
}

type stubGateway struct {
	result         gatewayproxy.Result
	probes, resets int
}

func (s *stubGateway) Probe() gatewayproxy.Result { s.probes++; return s.result }
func (s *stubGateway) Reset()                     { s.resets++ }

// 网关不受信任时（别人家、没信任过的网络），网关代理在线也不算出口，也不去探测。
func TestExitHealthIgnoresGatewayProxyWhenUntrusted(t *testing.T) {
	e, _, _, _ := newExitEngine(t, false)
	gw := &stubGateway{result: gatewayproxy.Result{Online: true, Detail: "网关 10.10.1.1 代理在线"}}
	e.SetGatewayProbe(gw)
	if exit, online, _ := e.ExitHealth(); exit == ExitGateway || online || gw.probes != 0 {
		t.Fatalf("untrusted gateway must not count as an egress: %s %v probes=%d", exit, online, gw.probes)
	}
}

// 所选出口不在时，受信任网关上的代理在线也算出口；所选出口在线时不去探测网关。
func TestExitHealthFallsBackToGatewayProxy(t *testing.T) {
	e, _, ex, _ := newExitEngine(t, true)
	gw := &stubGateway{result: gatewayproxy.Result{Online: true, Detail: "网关 10.10.1.1 代理在线"}}
	e.SetGatewayProbe(gw)

	exit, online, detail := e.ExitHealth()
	if exit != ExitGateway || !online || !strings.Contains(detail, "AXIS 不可用") || !strings.Contains(detail, "网关 10.10.1.1") {
		t.Fatalf("AXIS 不在而网关代理在线应休眠: %s %v %q", exit, online, detail)
	}

	gw.result = gatewayproxy.Result{Detail: "网关 192.168.1.1 不是代理"}
	if exit, online, _ := e.ExitHealth(); exit != ExitAXIS || online {
		t.Fatalf("网关不是代理应接管: %s %v", exit, online)
	}

	_ = e.SetExit(ExitMihomo)
	probes := gw.probes
	if exit, online, _ := e.ExitHealth(); exit != ExitMihomo || !online || gw.probes != probes || gw.resets == 0 {
		t.Fatalf("所选出口在线时应直接用它并重置探测: %s %v probes=%d resets=%d", exit, online, gw.probes-probes, gw.resets)
	}
	ex.running = false
	gw.result = gatewayproxy.Result{Online: true, Detail: "ok"}
	if exit, online, detail := e.ExitHealth(); exit != ExitGateway || !online || !strings.Contains(detail, "mihomo 不可用") {
		t.Fatalf("内置内核停了而网关代理在线应休眠: %s %v %q", exit, online, detail)
	}
}

func TestSetAXISDataPathReconnectsOnlyWhenAXISIsUp(t *testing.T) {
	e, tun, _, _ := newAXISEngine(t)
	if err := e.SetAXISDataPath(tunnel.AXISDataPathKernel); err != nil {
		t.Fatal(err)
	}
	if len(tun.connected) != 0 || tun.up != "" {
		t.Fatal("with AXIS as the exit, changing the AXIS data path must not touch the tunnel")
	}
	_ = e.SetExit(ExitAXIS)
	before := len(tun.connected)
	if err := e.SetAXISDataPath(tunnel.AXISDataPathUserspace); err != nil {
		t.Fatal(err)
	}
	if len(tun.connected) != before+1 || tun.up != tunnel.AXISService {
		t.Fatalf("AXIS up: the data path change must reconnect AXIS, connects=%v up=%q", tun.connected, tun.up)
	}
}

func TestKernelSwitchFailureFallsBackAndReconnects(t *testing.T) {
	e, tun, _, _ := newAXISEngine(t)
	tun.dataPath = tunnel.AXISDataPathUserspace
	tun.failKernel = true
	_ = e.SetExit(ExitAXIS)
	err := e.SetAXISDataPath(tunnel.AXISDataPathKernel)
	if err == nil || !strings.Contains(err.Error(), "已退回用户态") {
		t.Fatalf("want a fallback error, got %v", err)
	}
	if tun.dataPath != tunnel.AXISDataPathUserspace || tun.up != tunnel.AXISService {
		t.Fatalf("must fall back to userspace and stay connected, dataPath=%q up=%q", tun.dataPath, tun.up)
	}
}
