package main

import (
	"fmt"
	"runtime"
	"strings"
	"testing"

	"github.com/rivo/uniseg"
)

func TestMenuCoverage(t *testing.T) {
	commands := strings.Split("status|show|paths|ip|doctor|watch|ping|netcheck|up -f|up|down|restart|logs|genkey|pubkey|genpsk|init|pair|fingerprint|config|config edit|peer list|peer show|peer add|peer remove|version|help", "|")
	if runtime.GOOS == "linux" {
		commands = append(commands, "mesh", "mesh init", "mesh hub-init", "mesh sign", "mesh verify", "mesh connect", "mesh hub")
	}
	left := map[string]bool{}
	for _, cmd := range commands {
		left[cmd] = true
	}
	for i, a := range actions {
		if !left[a.command] {
			t.Fatalf("unexpected or duplicate %s", a.command)
		}
		delete(left, a.command)
		var m panel
		m.open("", nil, "")
		ready := m.key(int(a.key))
		if m.index != i || len(m.args) == 0 {
			t.Fatal("unreachable shortcut", a.command)
		}
		for m.page == "input" {
			m.value = "file with spaces"
			if a.fields[m.step] == moreCards {
				m.value = ""
			}
			ready = m.key(13)
		}
		if a.has("!") {
			if ready || m.page != "confirm" {
				t.Fatal("missing confirmation", a.command)
			}
			cancelled := m
			if cancelled.key(13) || cancelled.page != "menu" {
				t.Fatal("blank confirmed", a.command)
			}
			m.key('y')
			ready = m.key(13)
		}
		want := len(strings.Fields(a.command)) + len(a.fields)
		if len(a.fields) > 0 && a.fields[0] == meshHome {
			want++
		}
		if a.command == "mesh connect" {
			want += 3
		}
		if a.command == "mesh sign" {
			want++
		}
		if !ready || len(m.argv()) != want {
			t.Fatal(a.command, m.argv())
		}
		m.json = true
		if (m.argv()[len(m.argv())-1] == "--json") != a.has("J") {
			t.Fatal(a.command)
		}
	}
	if len(left) > 0 {
		t.Fatal(left)
	}
}
func TestSelectedPeer(t *testing.T) {
	key := strings.Repeat("a", 64)
	rs := rows([]Tunnel{{Name: "axis0", Peers: []Peer{{Key: key, Allowed: []string{"192.0.2.0/24", "2001:db8::2/128"}}}}})
	var m panel
	m.open(rs[0].id, rs, "")
	m.key('t')
	if m.value != "2001:db8::2" {
		t.Fatal(m.value)
	}
	m.key(27)
	m.key('h')
	if m.value != key || m.key(13) || m.value != "axis0" || !m.key(13) {
		t.Fatal(m.args)
	}
	m.back()
	m.key('z')
	m.value = "test.conf"
	m.key(13)
	m.key(13)
	if m.page != "confirm" || m.args[3] != key || m.key(3) {
		t.Fatal("remove without confirmation")
	}
	m.key('a')
	m.value = "new.conf"
	m.key(13)
	if m.value != "" {
		t.Fatal("add should not reuse an existing peer key")
	}
}
func TestPanelOutput(t *testing.T) {
	var out capture
	fmt.Fprint(&out, strings.Repeat("x", 300<<10))
	if !out.truncated || out.buf.Len() != 256<<10 {
		t.Fatal("output limit")
	}
	for _, line := range wrap("中文\033[2J\nmore", 4) {
		if strings.Contains(line, "\033") || uniseg.StringWidth(line) > 4 {
			t.Fatal(line)
		}
	}
	var m panel
	m.open("", nil, "")
	m.key('c')
	for _, b := range []byte("配置") {
		m.key(int(b))
	}
	m.key(127)
	if m.value != "配" {
		t.Fatal(m.value)
	}
	m.key(21)
	if m.value != "" || m.key(13) || m.page != "input" {
		t.Fatal("empty configuration path")
	}
}
