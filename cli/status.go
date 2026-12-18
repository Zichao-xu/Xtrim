package main

import (
	"bufio"
	"errors"
	"fmt"
	"io"
	"net"
	"os"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"time"
)

type Path struct {
	Endpoint string `json:"endpoint"`
	State    string `json:"state"`
	RTT      uint64 `json:"rtt_usec"`
}
type Peer struct {
	Key       string   `json:"public_key"`
	Protocol  uint64   `json:"protocol_version"`
	Endpoint  string   `json:"endpoint"`
	Allowed   []string `json:"allowed_ips"`
	Handshake uint64   `json:"last_handshake_time_sec"`
	Keepalive uint64   `json:"persistent_keepalive_interval"`
	RX        uint64   `json:"rx_bytes"`
	TX        uint64   `json:"tx_bytes"`
	Paths     []Path   `json:"paths"`
}
type Tunnel struct {
	Name      string   `json:"interface"`
	Port      uint64   `json:"listen_port"`
	Addresses []string `json:"addresses"`
	Peers     []Peer   `json:"peers"`
	Error     string   `json:"error,omitempty"`
}

var validName = regexp.MustCompile("^[A-Za-z0-9_][A-Za-z0-9_.-]*$")
var keyPattern = regexp.MustCompile("^[0-9a-f]{64}$")
var invalid = errors.New("incomplete or invalid tunnel reply")

func parse(r io.Reader, t *Tunnel) error {
	s := bufio.NewScanner(io.LimitReader(r, 128<<10))
	var p *Peer
	var path *Path
	var port, local, done bool
	for s.Scan() {
		line := s.Text()
		if done && line == "" {
			return nil
		}
		k, v, ok := strings.Cut(line, "=")
		if !ok || done || strings.IndexFunc(v, func(c rune) bool { return c < 32 || c > 126 }) >= 0 {
			return invalid
		}
		n, err := strconv.ParseUint(v, 10, 64)
		switch k {
		case "listen_port":
			if port || err != nil || n > 65535 {
				return invalid
			}
			port = true
			t.Port = n
		case "local_public_key":
			// Managed Mesh includes the local identity before the peer list.
			if !port || local || p != nil || !keyPattern.MatchString(v) {
				return invalid
			}
			local = true
		case "errno":
			if !port || v != "0" {
				return invalid
			}
			done = true
		case "public_key":
			if !port || !keyPattern.MatchString(v) {
				return invalid
			}
			t.Peers = append(t.Peers, Peer{Key: v, Allowed: []string{}, Paths: []Path{}})
			p = &t.Peers[len(t.Peers)-1]
			path = nil
		default:
			if p == nil {
				return invalid
			}
			switch k {
			case "endpoint":
				p.Endpoint = v
			case "allowed_ip":
				p.Allowed = append(p.Allowed, v)
			case "path_endpoint":
				p.Paths = append(p.Paths, Path{Endpoint: v})
				path = &p.Paths[len(p.Paths)-1]
			case "path_state":
				if path == nil {
					return invalid
				}
				path.State = v
			case "path_rtt_usec":
				if path == nil || err != nil {
					return invalid
				}
				path.RTT = n
			case "protocol_version", "last_handshake_time_sec", "persistent_keepalive_interval", "rx_bytes", "tx_bytes":
				if err != nil {
					return invalid
				}
				switch k {
				case "protocol_version":
					p.Protocol = n
				case "last_handshake_time_sec":
					p.Handshake = n
				case "persistent_keepalive_interval":
					p.Keepalive = n
				case "rx_bytes":
					p.RX = n
				case "tx_bytes":
					p.TX = n
				}
			}
		}
	}
	if e := s.Err(); e != nil {
		return e
	}
	return invalid
}
func query(name string, t *Tunnel) error {
	c, e := dial(name)
	if e != nil {
		return e
	}
	defer c.Close()
	if e = c.SetDeadline(time.Now().Add(2 * time.Second)); e != nil {
		return e
	}
	if _, e = io.WriteString(c, "get=1\n\n"); e != nil {
		return e
	}
	return parse(c, t)
}
func snapshot(name string) ([]Tunnel, error) {
	names := []string{name}
	if name == "" {
		var e error
		names, e = discover()
		if e != nil {
			return nil, e
		}
		sort.Strings(names)
	}
	all := make([]Tunnel, len(names))
	for i, n := range names {
		if !validName.MatchString(n) {
			return nil, errors.New("invalid interface name")
		}
		t := &all[i]
		t.Name = n
		t.Peers = []Peer{}
		t.Addresses = []string{}
		if e := query(n, t); e != nil {
			t.Peers = []Peer{}
			t.Port = 0
			switch {
			case errors.Is(e, os.ErrPermission):
				t.Error = "access denied; run as administrator"
			case errors.Is(e, invalid):
				t.Error = e.Error()
			case os.IsTimeout(e):
				t.Error = "status request timed out"
			default:
				t.Error = "unavailable; check the interface name and tunnel service"
			}
			continue
		}
		if dev, e := net.InterfaceByName(adapter(n)); e == nil {
			addrs, _ := dev.Addrs()
			for _, a := range addrs {
				t.Addresses = append(t.Addresses, a.String())
			}
		}
	}
	return all, nil
}
func size(b uint64) string {
	f := float64(b)
	for _, u := range []string{"B", "KiB", "MiB", "GiB", "TiB", "PiB"} {
		if f < 1024 {
			return fmt.Sprintf("%.1f %s", f, u)
		}
		f /= 1024
	}
	return fmt.Sprintf("%.1f EiB", f)
}
func (p Peer) age() string {
	if p.Handshake == 0 {
		return "none"
	}
	return (time.Duration(max(0, time.Now().Unix()-int64(p.Handshake))) * time.Second).String() + " ago"
}
func (p Peer) label() string {
	if len(p.Allowed) > 0 {
		return p.Allowed[0]
	}
	return p.Key[:12]
}
func (p Peer) details() []string {
	lines := []string{"Public key  " + p.Key, fmt.Sprintf("Protocol    v%d    Keepalive %ds", p.Protocol, p.Keepalive), "Endpoint    " + fallback(p.Endpoint), "Allowed     " + fallback(strings.Join(p.Allowed, ", ")), "Handshake   " + p.age(), "Received    " + size(p.RX) + "    Sent " + size(p.TX)}
	return append(lines, p.routes()...)
}
func fallback(s string) string {
	if s == "" {
		return "-"
	}
	return s
}
func (p Peer) routes() []string {
	if len(p.Paths) == 0 {
		return []string{"No path samples"}
	}
	var lines []string
	for _, a := range p.Paths {
		rtt := "-"
		if a.RTT > 0 {
			rtt = fmt.Sprintf("%.2f ms", float64(a.RTT)/1000)
		}
		lines = append(lines, fmt.Sprintf("%-6s  %-12s %s", a.State, rtt, a.Endpoint))
	}
	return lines
}
