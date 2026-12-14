package policy

import (
	"context"
	"path/filepath"
	"sync"
	"testing"
	"time"

	"github.com/wgsense/core/internal/config"
	"github.com/wgsense/core/internal/tunnel"
)

// crashingTunnel 模拟 darwinManager 跑 AXIS：axis-tun 进程退出后 Status 报断开。
// 守护循环在另一个 goroutine 里调用它，所以加锁。
type crashingTunnel struct {
	mockTunnel
	mu       sync.Mutex
	up       string
	connects []string
}

func (m *crashingTunnel) Connect(s string) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.up = s
	m.connects = append(m.connects, s)
	return nil
}
func (m *crashingTunnel) Disconnect(string) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.up = ""
	return nil
}
func (m *crashingTunnel) Status(s string) (tunnel.State, error) {
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.up != "" && m.up == s {
		return tunnel.StateConnected, nil
	}
	return tunnel.StateDisconnected, nil
}
func (m *crashingTunnel) AXISInfo() tunnel.AXISInfo    { return tunnel.AXISInfo{Bundled: true} }
func (m *crashingTunnel) AXISReady() error             { return nil }
func (m *crashingTunnel) SetAXISDataPath(string) error { return nil }

// crash 模拟 axis-tun 被 kill -9：没有经过 Disconnect，隧道就没了。
func (m *crashingTunnel) crash() {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.up = ""
}

func (m *crashingTunnel) snapshot() (string, []string) {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.up, append([]string(nil), m.connects...)
}

// 真实的守护循环（Engine.Start）在 axis-tun 崩溃后，过了宽限期会自己把 AXIS 连回来，
// 而且连的是 AXIS 不是 WireGuard。2026-12-14 真机实测时因服务未就绪、守护循环没跑，这一项没测到。
func TestGuardLoopReconnectsCrashedAXIS(t *testing.T) {
	cfg := config.Default()
	cfg.DesiredGuardEnabled = true
	cfg.IntervalSeconds = 1
	cfg.AutoUpGraceSeconds = 1
	tun := &crashingTunnel{up: "default"}
	e := New(cfg, mockLocation{trusted: false}, tun, mockHealth{connected: true}, &mockPause{})
	e.SetService("default")
	e.SetExitStore(filepath.Join(t.TempDir(), "exit.json"))
	if err := e.SetExit(ExitAXIS); err != nil {
		t.Fatal(err)
	}
	if up, _ := tun.snapshot(); up != tunnel.AXISService {
		t.Fatalf("switch must bring AXIS up, got %q", up)
	}

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() { _ = e.Start(ctx); close(done) }()
	t.Cleanup(func() { cancel(); <-done })

	time.Sleep(1500 * time.Millisecond) // 过了连接后的宽限期
	tun.crash()
	crashedAt := time.Now()

	deadline := time.Now().Add(8 * time.Second)
	for time.Now().Before(deadline) {
		up, connects := tun.snapshot()
		if up == tunnel.AXISService && len(connects) >= 2 {
			for _, s := range connects {
				if s != tunnel.AXISService {
					t.Fatalf("guard connected %q while AXIS is the exit", s)
				}
			}
			t.Logf("AXIS reconnected %s after the crash", time.Since(crashedAt).Round(100*time.Millisecond))
			return
		}
		time.Sleep(100 * time.Millisecond)
	}
	up, connects := tun.snapshot()
	t.Fatalf("guard loop did not reconnect AXIS: up=%q connects=%v", up, connects)
}
