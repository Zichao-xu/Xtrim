//go:build !windows

package main

import (
	"errors"
	"net"
	"os"
	"os/exec"
	"runtime"
	"strings"
	"syscall"
	"time"
)

const dir = "/var/run/axis"

func dial(n string) (net.Conn, error) {
	return net.DialTimeout("unix", dir+"/"+n+".sock", 2*time.Second)
}
func discover() ([]string, error) {
	files, e := os.ReadDir(dir)
	if os.IsNotExist(e) {
		return nil, nil
	}
	var names []string
	for _, f := range files {
		if n, ok := strings.CutSuffix(f.Name(), ".sock"); ok && validName.MatchString(n) {
			names = append(names, n)
		}
	}
	return names, e
}
func console() (func(), error) { return func() {}, nil }
func service(action, n string) error {
	if runtime.GOOS == "darwin" {
		target := "system/" + n
		switch action {
		case "up":
			return run("launchctl", "kickstart", target)
		case "down":
			return run("launchctl", "kill", "SIGTERM", target)
		case "restart":
			return run("launchctl", "kickstart", "-k", target)
		case "logs":
			return run("log", "show", "--last", "10m", "--predicate", `process == "axis-tun"`)
		}
	}
	if _, e := os.Stat("/etc/init.d/axis"); e == nil && n == "axis" {
		if action == "logs" {
			return run("logread", "-e", "axis-tun")
		}
		return run("/etc/init.d/axis", verbs[action])
	}
	if _, e := exec.LookPath("systemctl"); e != nil {
		return errors.New("no supported service manager; use up -f FILE")
	}
	if action == "logs" {
		return run("journalctl", "--no-pager", "-n", "80", "-u", n+".service")
	}
	return run("systemctl", verbs[action], n+".service")
}
func foreground(bin string, a []string) error {
	p, e := exec.LookPath(bin)
	if e != nil {
		return e
	}
	return syscall.Exec(p, append([]string{bin}, a...), os.Environ())
}
func adapter(n string) string { return n }

func interrupted(state *os.ProcessState) bool {
	if state == nil {
		return false
	}
	status, ok := state.Sys().(syscall.WaitStatus)
	return ok && status.Signaled() && status.Signal() == syscall.SIGINT
}
