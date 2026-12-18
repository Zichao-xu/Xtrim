package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"time"
)

const brand = "AXIS"
const heading = brand + "  /  "

// The release builder injects the Git tag for all six client binaries.
var version = "dev"

const help = heading + `Post-quantum IP tunnel and Mesh

  axis                                  interactive UI, or status if piped
  axis status|show|paths|ip|doctor [IFACE] [--json]
  axis peer list [IFACE] | peer show KEY_PREFIX [IFACE]
  axis tui [IFACE] [--no-color] | watch [IFACE]
  axis ping IP | netcheck [IFACE]
  axis up -f FILE                       run a tunnel in the foreground
  axis up|down|restart|logs [SERVICE]    installed AXIS service
  axis genkey FILE | pubkey FILE | genpsk FILE
  axis init FILE | config FILE | config edit FILE
  axis fingerprint PEER.pub
  axis pair FILE PEER.pub PAIR
  axis peer add FILE PEER.pub PAIR CIDR [HOST:PORT]
  axis peer remove FILE PUBLIC_KEY
  axis mesh [ARGS...]                   Signed network membership (Linux, macOS)
  axis link SSH_DESTINATION             Link Mac to a trusted OpenWrt router
  axis connect [--exit-v4]              Connect a linked Mac (IPv6 stays local)
  axis connect [NETWORK] [--lan DEVICE] [--via IPv4]
               [--seed MEMBER_IP@ADDRESS] [--assist ADDRESS]
               [--tcp] [--derp https://HOST] [--ice-net CIDR] [--turn-file ABSOLUTE_PATH]
               [--via-member MEMBER_IP | --share-relay] [--idle-test]
               [--mapping METHOD --gateway IPv4 --lease SECONDS]
  axis connect NETWORK --watch          Reload a direct group on SIGHUP
  axis connect --exit-node ID_OR_IP    Use a signed group exit on macOS
  axis peers [--json]                   List signed members
  axis version | help

Init creates FILE.pub. Compare card fingerprints before pairing.
Use the same pair file on both devices. Changes apply on the next start. Use show for all peer fields.
TUI: m for all actions, arrows or j/k to move, Enter for details, p for paths, q to quit.`

var verbs = map[string]string{"up": "start", "down": "stop", "restart": "restart"}

func run(bin string, args ...string) error {
	c := exec.Command(bin, args...)
	c.Stdin = os.Stdin
	c.Stdout = os.Stdout
	c.Stderr = os.Stderr
	return c.Run()
}
func clientPath() (string, error) {
	path, err := os.Executable()
	if err != nil {
		return "", err
	}
	return filepath.EvalSymlinks(path)
}

func enginePath() (string, error) {
	exe, e := clientPath()
	if e != nil {
		return "", e
	}
	bin := "axis-tun"
	if runtime.GOOS == "windows" {
		bin += ".exe"
	}
	path := filepath.Join(filepath.Dir(exe), bin)
	if _, e := os.Stat(path); e != nil {
		return "", errors.New("keep the matching axis-tun engine beside axis")
	}
	return path, nil
}
func tunnel(args ...string) error {
	path, e := enginePath()
	if e != nil {
		return e
	}
	// An older engine can still accept raw key profiles. Require the PQ validator.
	if e := run(path, "check", args[1]); e != nil {
		return errors.New("use a paired profile and the matching AXIS engine")
	}
	return foreground(path, args)
}
func main() {
	if e := cli(os.Args[1:]); e != nil {
		fmt.Fprintln(os.Stderr, brand+":", e)
		os.Exit(1)
	}
}
func cli(args []string) error {
	if len(args) == 2 && args[0] == "--mesh-derp-fd" && runtime.GOOS != "windows" {
		return relayClient(args[1])
	}
	if len(args) > 0 && runtime.GOOS == "darwin" {
		switch args[0] {
		case "link":
			exe, err := clientPath()
			if err != nil {
				return err
			}
			return foreground("/bin/bash", append([]string{filepath.Join(filepath.Dir(exe), "lib", "axis-mesh", "link.sh")}, args[1:]...))
		case "connect", "peers":
			if os.Geteuid() != 0 {
				exe, err := clientPath()
				if err != nil {
					return err
				}
				return foreground("/usr/bin/sudo", append([]string{exe}, args...))
			}
			if args[0] == "connect" && (len(args) == 1 || len(args) == 2 && args[1] == "--exit-v4") {
				var err error
				args, err = linkedArgs(args)
				if err != nil {
					return err
				}
			}
		}
	}
	if len(args) > 0 && (args[0] == "connect" || args[0] == "peers") {
		args = append([]string{"mesh"}, args...)
	}
	if len(args) > 0 && args[0] == "mesh" {
		if runtime.GOOS != "linux" && runtime.GOOS != "darwin" {
			return errors.New("Mesh requires Linux or macOS")
		}
		exe, err := clientPath()
		if err != nil {
			return err
		}
		dir := filepath.Dir(exe)
		bin := filepath.Join(dir, "lib", "axis-mesh", "axis-mesh")
		if _, err := os.Stat(bin); os.IsNotExist(err) {
			bin = filepath.Join(dir, "axis-mesh")
		}
		if _, err := os.Stat(bin); err != nil {
			return errors.New("install the AXIS bundle with Mesh support")
		}
		if len(args) == 1 || (len(args) == 2 && (args[1] == "--help" || args[1] == "help")) {
			help, err := exec.Command(bin, "--help").Output()
			if err == nil {
				fmt.Print(strings.ReplaceAll(string(help), "axis-mesh ", "axis mesh "))
			}
			return err
		}
		if len(args) > 1 {
			for i, arg := range args {
				if arg == "--derp" && i+1 < len(args) {
					if _, err := relayAddress(args[i+1]); err != nil {
						return err
					}
					args = append(args, "--derp-client", exe)
					break
				}
			}
		}
		return foreground(bin, args[1:])
	}
	var a []string
	jsonOut, color := false, os.Getenv("NO_COLOR") == ""
	for _, s := range args {
		switch s {
		case "--json":
			jsonOut = true
		case "--no-color":
			color = false
		default:
			a = append(a, s)
		}
	}
	if len(a) == 0 {
		if !jsonOut && interactive() {
			return tui("", color)
		}
		a = []string{"status"}
	}
	cmd, a := a[0], a[1:]
	bad := errors.New("invalid arguments; run axis help")
	var key string
	if cmd == "peer" && len(a) > 0 {
		switch a[0] {
		case "list":
			cmd = "status"
			a = a[1:]
		case "show":
			if len(a) < 2 || a[1] == "" {
				return bad
			}
			key = a[1]
			cmd = "show"
			a = a[2:]
		}
	}
	if cmd == "status" {
		for i, s := range a {
			if s == "--verbose" {
				cmd = "show"
				a = append(a[:i], a[i+1:]...)
				break
			}
		}
	}
	if jsonOut && cmd != "show" && cmd != "status" && cmd != "paths" && cmd != "ip" && cmd != "doctor" {
		return bad
	}
	switch cmd {
	case "help", "--help", "-h":
		fmt.Println(help)
		return nil
	case "version", "--version":
		fmt.Printf("%s %s (%s/%s)\n", brand, version, runtime.GOOS, runtime.GOARCH)
		return nil
	case "genkey", "pubkey", "genpsk", "init", "config", "peer", "pair", "fingerprint":
		return config(cmd, a)
	case "ping":
		if len(a) != 1 || net.ParseIP(a[0]) == nil {
			return errors.New("specify a numeric IP")
		}
		if runtime.GOOS == "windows" {
			return run("ping", "-n", "3", a[0])
		}
		if strings.Contains(a[0], ":") && runtime.GOOS == "darwin" {
			return run("ping6", "-c", "3", a[0])
		}
		return run("ping", "-c", "3", a[0])
	case "up", "down", "restart", "logs":
		if cmd == "up" && len(a) == 2 && a[0] == "-f" {
			return tunnel(a...)
		}
		n := "axis"
		if len(a) == 1 {
			n = a[0]
		}
		if len(a) > 1 || !validName.MatchString(n) || (runtime.GOOS != "windows" && !strings.Contains(strings.ToLower(n), "axis")) {
			return errors.New("specify an installed AXIS service name")
		}
		return service(cmd, n)
	case "netcheck":
		if len(a) > 1 {
			return bad
		}
		if len(a) == 1 {
			return netcheck(a[0])
		}
		return netcheck("")
	case "show", "status", "ip", "paths", "doctor", "tui", "watch":
	default:
		return bad
	}
	if len(a) > 1 {
		return bad
	}
	name := ""
	if len(a) == 1 {
		name = a[0]
	}
	if cmd == "tui" {
		return tui(name, color)
	}
	for {
		ts, e := snapshot(name)
		if e != nil {
			return e
		}
		count := 0
		failed := false
		for i, t := range ts {
			if t.Error != "" {
				failed = true
			}
			if key != "" {
				ts[i].Peers = nil
				for _, p := range t.Peers {
					if strings.HasPrefix(p.Key, key) {
						ts[i].Peers = append(ts[i].Peers, p)
						count++
					}
				}
			}
		}
		if key != "" && count != 1 {
			return errors.New("specify a unique peer public key prefix and interface")
		}
		if jsonOut {
			if e = json.NewEncoder(os.Stdout).Encode(ts); e != nil {
				return e
			}
		} else {
			printStatus(cmd, ts)
		}
		if cmd != "watch" {
			if failed {
				return errors.New("some tunnels could not be queried")
			}
			if cmd == "doctor" && len(ts) == 0 {
				return errors.New("no status endpoints found")
			}
			return nil
		}
		time.Sleep(time.Second)
	}
}
func printStatus(cmd string, ts []Tunnel) {
	if len(ts) == 0 {
		fmt.Println("No running tunnels found. Start one with axis up -f FILE.")
		return
	}
	for _, t := range ts {
		if t.Error != "" {
			fmt.Println(t.Name, t.Error)
			continue
		}
		addr := fallback(strings.Join(t.Addresses, ", "))
		if cmd == "ip" {
			fmt.Println(t.Name, addr)
			continue
		}
		fmt.Printf("%s  |  %s  |  UDP %d  |  %d peers\n", t.Name, addr, t.Port, len(t.Peers))
		if cmd == "doctor" {
			fmt.Println("  Local status reachable. Handshake age does not prove reachability.")
			if len(t.Addresses) == 0 {
				fmt.Println("  No local address reported. Check Interface Address.")
			}
			if len(t.Peers) == 0 {
				fmt.Println("  No peers configured.")
			}
		}
		for _, p := range t.Peers {
			fmt.Printf("  %-20s  %.12s  handshake %s  RX %s  TX %s\n", p.label(), p.Key, p.age(), size(p.RX), size(p.TX))
			if cmd == "show" {
				fmt.Println("    " + strings.Join(p.details(), "\n    "))
			}
			if cmd == "doctor" {
				if len(p.Allowed) == 0 {
					fmt.Println("    No allowed IPs. Check peer routes.")
				}
				if p.Handshake == 0 {
					if p.Endpoint == "" {
						fmt.Println("    Waiting for an incoming handshake; no endpoint known.")
					} else {
						fmt.Println("    No current session. Try axis ping with the peer tunnel IP.")
					}
				}
			}
			if cmd == "paths" || cmd == "doctor" {
				fmt.Println("    " + strings.Join(p.routes(), "\n    "))
			}
		}
	}
}

// Ask the OS for the selected source without sending any packets.
func netcheck(name string) error {
	ts, e := snapshot(name)
	if e != nil {
		return e
	}
	checked, failed := 0, 0
	for _, t := range ts {
		if t.Error != "" {
			fmt.Println(t.Name, t.Error)
			failed++
			continue
		}
		for _, p := range t.Peers {
			eps := []string{p.Endpoint}
			for _, path := range p.Paths {
				if path.Endpoint != p.Endpoint {
					eps = append(eps, path.Endpoint)
				}
			}
			for _, ep := range eps {
				if ep == "" {
					continue
				}
				h, _, err := net.SplitHostPort(ep)
				if err != nil || net.ParseIP(h) == nil {
					return invalid
				}
				checked++
				c, err := net.DialTimeout("udp", ep, time.Second)
				if err != nil {
					fmt.Println(t.Name, ep, "no local UDP route")
					failed++
					continue
				}
				fmt.Println(t.Name, ep, "local UDP source", c.LocalAddr().(*net.UDPAddr).IP)
				c.Close()
			}
		}
	}
	if failed != 0 {
		return errors.New("check local routes and tunnel status")
	}
	if checked == 0 {
		return errors.New("no known endpoints to check")
	}
	return nil
}
