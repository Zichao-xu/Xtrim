package main

import (
	"errors"
	"github.com/Microsoft/go-winio"
	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/svc/mgr"
	"net"
	"os"
	"strings"
	"time"
	"unsafe"
)

func dial(n string) (net.Conn, error) {
	d := 2 * time.Second
	return winio.DialPipe(`\\.\pipe\axis\`+n, &d)
}

const prefix = "AxisTunnel$"

func discover() ([]string, error) {
	m, e := mgr.Connect()
	if e != nil {
		return nil, errors.New("cannot list services; run as administrator")
	}
	defer m.Disconnect()
	names, e := m.ListServices()
	var out []string
	for _, s := range names {
		if n, ok := strings.CutPrefix(s, prefix); ok {
			out = append(out, n)
		}
	}
	return out, e
}
func console() (func(), error) {
	h := windows.Stdout
	var old uint32
	if e := windows.GetConsoleMode(h, &old); e != nil {
		return nil, e
	}
	return func() { windows.SetConsoleMode(h, old) }, windows.SetConsoleMode(h, old|windows.ENABLE_VIRTUAL_TERMINAL_PROCESSING)
}
func service(action, n string) error {
	if action == "logs" {
		return run("powershell.exe", "-NoProfile", "-Command", `Get-Content -Tail 80 -LiteralPath (Join-Path $env:ProgramData 'AXIS\`+n+`.log') -ErrorAction Stop`)
	}
	if action == "restart" {
		return run("powershell.exe", "-NoProfile", "-Command", "Restart-Service -Name '"+prefix+n+"' -ErrorAction Stop")
	}
	return run("sc.exe", verbs[action], prefix+n)
}
func foreground(bin string, a []string) error { return run(bin, a...) }

// Match the same miniport description as axis-tun-win.c:find_adapter.
func adapter(_ string) string {
	var size uint32
	if windows.GetAdaptersAddresses(windows.AF_UNSPEC, 0, 0, nil, &size) != windows.ERROR_BUFFER_OVERFLOW || size == 0 {
		return ""
	}
	buf := make([]byte, size)
	a := (*windows.IpAdapterAddresses)(unsafe.Pointer(&buf[0]))
	if windows.GetAdaptersAddresses(windows.AF_UNSPEC, 0, 0, a, &size) != nil {
		return ""
	}
	for ; a != nil; a = a.Next {
		if windows.UTF16PtrToString(a.Description) == "AXIS Tunnel" {
			return windows.UTF16PtrToString(a.FriendlyName)
		}
	}
	return ""
}

func interrupted(state *os.ProcessState) bool {
	return state != nil && uint32(state.ExitCode()) == 0xc000013a
}
