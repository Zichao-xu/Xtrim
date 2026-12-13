//go:build !windows

package tunnel

import (
	"fmt"
	"net"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

// fakeAXIS 写一个假的 axis-tun（shell 脚本），按 body 行事。
func fakeAXIS(t *testing.T, body string) string {
	t.Helper()
	path := filepath.Join(t.TempDir(), "axis-tun")
	script := "#!/bin/sh\n[ \"$1\" = -f ] || { echo 'usage' >&2; exit 2; }\n" + body + "\n"
	if err := os.WriteFile(path, []byte(script), 0755); err != nil {
		t.Fatal(err)
	}
	return path
}

type logSink struct {
	mu    sync.Mutex
	lines []string
}

func (l *logSink) logf(f string, a ...any) {
	l.mu.Lock()
	defer l.mu.Unlock()
	l.lines = append(l.lines, fmt.Sprintf(f, a...))
}

func (l *logSink) has(sub string) bool {
	l.mu.Lock()
	defer l.mu.Unlock()
	for _, line := range l.lines {
		if strings.Contains(line, sub) {
			return true
		}
	}
	return false
}

const readyLine = `echo "axis-tun: utun99, 1 peer(s), aead test, udp :51830, 1 lane(s), 0 crypto worker(s)" >&2`

func TestAXISProcStartStop(t *testing.T) {
	bin := fakeAXIS(t, `trap 'echo "axis-tun: stopping" >&2; exit 0' TERM
echo "axis-tun: warming up" >&2
`+readyLine+`
while :; do sleep 0.05; done`)
	var log logSink
	p, err := startAXIS(bin, "/dev/null", t.TempDir(), 5*time.Second, log.logf)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { p.stop(time.Second) })
	if p.iface != "utun99" || p.exited() {
		t.Fatalf("iface=%q exited=%v", p.iface, p.exited())
	}
	p.stop(3 * time.Second)
	if !p.exited() {
		t.Fatal("process must be gone after stop")
	}
	for _, want := range []string{"AXIS: axis-tun: warming up", "AXIS 已启动", "AXIS: axis-tun: stopping", "AXIS 已停止"} {
		if !log.has(want) {
			t.Errorf("日志缺少 %q: %v", want, log.lines)
		}
	}
	if log.has("意外退出") {
		t.Fatal("a requested stop is not a crash")
	}
}

func TestAXISProcStopKillsStubbornChild(t *testing.T) {
	bin := fakeAXIS(t, `trap '' TERM
`+readyLine+`
while :; do sleep 0.05; done`)
	var log logSink
	p, err := startAXIS(bin, "/dev/null", t.TempDir(), 5*time.Second, log.logf)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { p.stop(time.Second) })
	p.stop(300 * time.Millisecond)
	if !p.exited() || !log.has("强制结束") {
		t.Fatalf("stubborn child must be killed: exited=%v log=%v", p.exited(), log.lines)
	}
}

func TestAXISProcCrashIsDetectedAndLogged(t *testing.T) {
	bin := fakeAXIS(t, readyLine+`
sleep 0.2
echo "axis-tun: fatal: sendmsg failed" >&2
exit 3`)
	var log logSink
	p, err := startAXIS(bin, "/dev/null", t.TempDir(), 5*time.Second, log.logf)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { p.stop(time.Second) })
	select {
	case <-p.done:
	case <-time.After(5 * time.Second):
		t.Fatal("crash not detected")
	}
	if !p.exited() {
		t.Fatal("exited() must report the crash")
	}
	deadline := time.Now().Add(2 * time.Second)
	for !log.has("意外退出") && time.Now().Before(deadline) {
		time.Sleep(10 * time.Millisecond)
	}
	if !log.has("AXIS 意外退出（退出码 3）") || !log.has("sendmsg failed") {
		t.Fatalf("crash must be logged with its reason: %v", log.lines)
	}
	if _, err := p.uapiGet(); err == nil {
		t.Fatal("uapiGet on a dead child must fail")
	}
}

func TestAXISProcEarlyExitReportsOutput(t *testing.T) {
	bin := fakeAXIS(t, `echo "/x/axis0.conf:4: cannot parse" >&2
exit 2`)
	_, err := startAXIS(bin, "/dev/null", t.TempDir(), 5*time.Second, nil)
	if err == nil || !strings.Contains(err.Error(), "cannot parse") || !strings.Contains(err.Error(), "退出码 2") {
		t.Fatalf("err = %v", err)
	}
}

func TestAXISProcStartTimeout(t *testing.T) {
	bin := fakeAXIS(t, `echo "axis-tun: resolving" >&2
while :; do sleep 0.05; done`)
	start := time.Now()
	_, err := startAXIS(bin, "/dev/null", t.TempDir(), 300*time.Millisecond, nil)
	if err == nil || !strings.Contains(err.Error(), "没有就绪") {
		t.Fatalf("err = %v", err)
	}
	if time.Since(start) > 4*time.Second {
		t.Fatal("timeout path took too long")
	}
}

// serveUAPI 在 dir/iface.sock 上扮演 axis-tun 的 UAPI。
func serveUAPI(t *testing.T, dir, iface, reply string) {
	t.Helper()
	ln, err := net.Listen("unix", filepath.Join(dir, iface+".sock"))
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { ln.Close() })
	go func() {
		for {
			c, err := ln.Accept()
			if err != nil {
				return
			}
			buf := make([]byte, 7)
			if n, _ := c.Read(buf); string(buf[:n]) == "get=1\n\n" {
				_, _ = c.Write([]byte(reply))
			} else {
				_, _ = c.Write([]byte("errno=22\n\n"))
			}
			c.Close()
		}
	}()
}

func TestAXISUAPIGet(t *testing.T) {
	// unix 套接字路径有长度上限，t.TempDir() 在 macOS 上太长
	dir, err := os.MkdirTemp("/tmp", "axu")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { os.RemoveAll(dir) })
	bin := fakeAXIS(t, readyLine+"\nwhile :; do sleep 0.05; done")
	p, err := startAXIS(bin, "/dev/null", dir, 5*time.Second, nil)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { p.stop(time.Second) })
	defer p.stop(time.Second)
	serveUAPI(t, dir, p.iface, testAXISUAPI+"errno=0\n\n")
	ipc, err := p.uapiGet()
	if err != nil {
		t.Fatal(err)
	}
	st := parseUAPIStats(ipc)
	if st.LastHandshakeUnix != 1765700000 || len(st.Paths) != 2 || strings.Contains(ipc, "errno") {
		t.Fatalf("ipc=%q stats=%+v", ipc, st)
	}
}

func TestAXISUAPIGetErrno(t *testing.T) {
	dir, err := os.MkdirTemp("/tmp", "axu")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { os.RemoveAll(dir) })
	serveUAPI(t, dir, "utun5", "errno=95\n\n")
	if _, err := axisUAPIGet(filepath.Join(dir, "utun5.sock"), time.Second); err == nil || !strings.Contains(err.Error(), "95") {
		t.Fatalf("err = %v", err)
	}
}

func TestStopStaleAXISIgnoresOtherProcesses(t *testing.T) {
	pidFile := filepath.Join(t.TempDir(), "axis-tun.pid")
	// 自己的 pid：进程名不是 axis-tun，不能动它
	_ = os.WriteFile(pidFile, []byte(fmt.Sprint(os.Getpid())), 0644)
	stopStaleAXIS(pidFile, nil)
	if _, err := os.Stat(pidFile); !os.IsNotExist(err) {
		t.Fatal("pid file should be consumed")
	}
}

func TestStopStaleAXISStopsLeftover(t *testing.T) {
	bin := fakeAXIS(t, readyLine+"\nwhile :; do sleep 0.05; done")
	p, err := startAXIS(bin, "/dev/null", t.TempDir(), 5*time.Second, nil)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { p.stop(time.Second) })
	pidFile := filepath.Join(t.TempDir(), "axis-tun.pid")
	_ = os.WriteFile(pidFile, []byte(fmt.Sprint(p.pid())), 0644)
	stopStaleAXIS(pidFile, nil)
	select {
	case <-p.done:
	case <-time.After(5 * time.Second):
		t.Fatal("leftover axis-tun not stopped")
	}
}
