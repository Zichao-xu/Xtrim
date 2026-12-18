//go:build !windows

package tunnel

import (
	"bufio"
	"errors"
	"fmt"
	"net"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"
)

// axisProc 是一个运行中的 axis-tun 子进程。
// 它的 stdout/stderr 逐行转进 Xtrim 的日志；进程退出由 done 通知，非主动停止即视为崩溃。
type axisProc struct {
	cmd      *exec.Cmd
	iface    string
	uapiDir  string
	logf     func(string, ...any)
	done     chan struct{}
	stopping atomic.Bool

	mu      sync.Mutex
	exitErr error
	tail    []string
}

const axisTailLines = 12

// startAXIS 启动 axis-tun -f conf，等它报出接口名（UAPI 套接字此时已就绪）。
// 子进程在 timeout 内没有就绪或提前退出都算失败，错误里带上它最后的输出。
func startAXIS(bin, conf, uapiDir string, timeout time.Duration, logf func(string, ...any)) (*axisProc, error) {
	return launchAXIS(exec.Command(bin, "-f", conf), false, uapiDir, timeout, logf)
}

func launchAXIS(cmd *exec.Cmd, mesh bool, uapiDir string, timeout time.Duration, logf func(string, ...any)) (*axisProc, error) {
	if logf == nil {
		logf = func(string, ...any) {}
	}
	r, w, err := os.Pipe()
	if err != nil {
		return nil, err
	}

	cmd.Stdout, cmd.Stderr = w, w
	// 自成进程组：终端里的 Ctrl-C 只发给 daemon，由 daemon 按顺序拆隧道再停它。
	cmd.SysProcAttr = &syscall.SysProcAttr{Setpgid: true}
	if err := cmd.Start(); err != nil {
		r.Close()
		w.Close()
		return nil, fmt.Errorf("启动 axis-tun: %w", err)
	}
	w.Close()
	p := &axisProc{cmd: cmd, uapiDir: uapiDir, logf: logf, done: make(chan struct{})}
	ready := make(chan string, 1)
	output := make(chan struct{})
	go func() {
		defer close(output)
		defer r.Close()
		sc := bufio.NewScanner(r)
		sc.Buffer(make([]byte, 64*1024), 64*1024)
		sent := false
		var device string
		for sc.Scan() {
			line := strings.TrimRight(sc.Text(), "\r")
			if line == "" {
				continue
			}
			p.remember(line)
			logf("AXIS: %s", line)
			if !sent {
				if iface, ok := parseAXISReadyLine(line); ok {
					device = iface
				}
				// Mesh prints its interface before the authenticated peer and routes exist.
				if device != "" && (!mesh || strings.HasPrefix(line, "Signed peer ")) {
					ready <- device
					sent = true
				}
			}
		}
	}()
	go func() {
		err := cmd.Wait()
		<-output // 先收完输出，崩溃原因才完整
		p.mu.Lock()
		p.exitErr = err
		p.mu.Unlock()
		close(p.done)
		if !p.stopping.Load() {
			logf("AXIS 意外退出（%s）%s", describeExit(err), p.tailNote())
		}
	}()

	select {
	case iface := <-ready:
		p.iface = iface
		logf("AXIS 已启动: pid=%d 接口=%s", cmd.Process.Pid, iface)
		return p, nil
	case <-p.done:
		return nil, fmt.Errorf("axis-tun 启动即退出（%s）%s", describeExit(p.waitErr()), p.tailNote())
	case <-time.After(timeout):
		p.stop(2 * time.Second)
		return nil, fmt.Errorf("axis-tun %s 内没有就绪%s", timeout, p.tailNote())
	}
}

func (p *axisProc) remember(line string) {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.tail = append(p.tail, line)
	if len(p.tail) > axisTailLines {
		p.tail = p.tail[len(p.tail)-axisTailLines:]
	}
}

// tailNote 取最后几行输出说明原因（axis-tun 出错时最后一行通常就是原因）。
func (p *axisProc) tailNote() string {
	p.mu.Lock()
	defer p.mu.Unlock()
	if len(p.tail) == 0 {
		return ""
	}
	n := len(p.tail)
	from := n - 3
	if from < 0 {
		from = 0
	}
	return "：" + strings.Join(p.tail[from:], " | ")
}

func (p *axisProc) waitErr() error {
	p.mu.Lock()
	defer p.mu.Unlock()
	return p.exitErr
}

func describeExit(err error) string {
	if err == nil {
		return "退出码 0"
	}
	var ee *exec.ExitError
	if errors.As(err, &ee) {
		if ws, ok := ee.Sys().(syscall.WaitStatus); ok && ws.Signaled() {
			return "信号 " + ws.Signal().String()
		}
		return "退出码 " + strconv.Itoa(ee.ExitCode())
	}
	return err.Error()
}

// exited 子进程是否已经退出（崩溃或被停止）。
func (p *axisProc) exited() bool {
	select {
	case <-p.done:
		return true
	default:
		return false
	}
}

// stop 先 SIGTERM（axis-tun 收到后关接口、删套接字），超时再 SIGKILL。
func (p *axisProc) stop(grace time.Duration) {
	p.stopping.Store(true)
	if p.exited() {
		return
	}
	_ = p.cmd.Process.Signal(syscall.SIGTERM)
	select {
	case <-p.done:
		p.logf("AXIS 已停止")
		return
	case <-time.After(grace):
	}
	p.logf("AXIS %s 内没有退出，强制结束", grace)
	_ = p.cmd.Process.Kill()
	select {
	case <-p.done:
	case <-time.After(2 * time.Second):
	}
}

func (p *axisProc) pid() int { return p.cmd.Process.Pid }

// uapiGet 向 axis-tun 的 UAPI 套接字发 get=1，返回 errno 之前的键值行。
func (p *axisProc) uapiGet() (string, error) {
	if p.exited() {
		return "", errors.New("axis-tun 已退出")
	}
	return axisUAPIGet(filepath.Join(p.uapiDir, p.iface+".sock"), 3*time.Second)
}

func axisUAPIGet(sock string, timeout time.Duration) (string, error) {
	c, err := net.DialTimeout("unix", sock, timeout)
	if err != nil {
		return "", err
	}
	defer c.Close()
	_ = c.SetDeadline(time.Now().Add(timeout))
	if _, err := c.Write([]byte("get=1\n\n")); err != nil {
		return "", err
	}
	var b strings.Builder
	sc := bufio.NewScanner(c)
	for sc.Scan() {
		line := sc.Text()
		if line == "" {
			break
		}
		if v, ok := strings.CutPrefix(line, "errno="); ok {
			if v != "0" {
				return "", fmt.Errorf("UAPI errno=%s", v)
			}
			return b.String(), nil
		}
		b.WriteString(line)
		b.WriteByte('\n')
	}
	if err := sc.Err(); err != nil {
		return "", err
	}
	return "", errors.New("UAPI 回复不完整")
}

// stopStaleAXIS 结束上次 daemon 被强杀后留下的 axis-tun（按 pid 文件，确认进程名再动手）。
func stopStaleAXIS(pidFile string, logf func(string, ...any)) {
	data, err := os.ReadFile(pidFile)
	if err != nil {
		return
	}
	defer os.Remove(pidFile)
	pid, err := strconv.Atoi(strings.TrimSpace(string(data)))
	if err != nil || pid <= 1 {
		return
	}
	out, err := exec.Command("/bin/ps", "-p", strconv.Itoa(pid), "-o", "args=").Output()
	if err != nil || (!strings.Contains(string(out), "axis-tun") && !strings.Contains(string(out), "/axis-mesh connect")) {
		return
	}
	if logf != nil {
		logf("结束上次残留的 axis-tun: pid=%d", pid)
	}
	_ = syscall.Kill(pid, syscall.SIGTERM)
	for i := 0; i < 50; i++ {
		if syscall.Kill(pid, 0) != nil {
			return
		}
		time.Sleep(100 * time.Millisecond)
	}
	_ = syscall.Kill(pid, syscall.SIGKILL)
}
