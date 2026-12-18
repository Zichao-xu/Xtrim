package main

import (
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestStatus(t *testing.T) {
	key := strings.Repeat("a", 64)
	reply := "listen_port=1\npublic_key=" + key + "\nallowed_ip=192.0.2.1/32\nallowed_ip=2001:db8::/64\nrx_bytes=1024\ntx_bytes=512\npath_endpoint=[::1]:1\npath_state=up\npath_rtt_usec=1210\npath_endpoint=127.0.0.1:1\npath_state=down\npublic_key=" + strings.Repeat("b", 64) + "\nerrno=0\n\n"
	var s Tunnel
	if e := parse(strings.NewReader(reply), &s); e != nil {
		t.Fatal(e)
	}
	if len(s.Peers) != 2 || len(s.Peers[0].Allowed) != 2 || len(s.Peers[0].Paths) != 2 || s.Peers[1].RX != 0 || !strings.Contains(s.Peers[0].routes()[0], "1.21 ms") {
		t.Fatal(s)
	}
	for _, bad := range []string{reply[:len(reply)-1], strings.Replace(reply, "errno=0", "errno=1", 1), strings.Replace(reply, "up", "\033[H", 1), "path_state=up\nerrno=0\n\n", strings.Replace(reply, "1024", "-1", 1)} {
		if parse(strings.NewReader(bad), &Tunnel{}) == nil {
			t.Error("accepted invalid reply")
		}
	}
}
func TestNavigation(t *testing.T) {
	ts := []Tunnel{{Name: "axis0"}}
	for i := 0; i < 16; i++ {
		ts[0].Peers = append(ts[0].Peers, Peer{Key: fmt.Sprintf("%064x", i), Allowed: []string{fmt.Sprintf("192.0.2.%d/32", i+1)}})
	}
	rs := rows(ts)
	var v view
	for range 15 {
		v.key('j', len(rs))
	}
	if !strings.Contains(v.frame(rs, 80, 8, false), "192.0.2.16") {
		t.Fatal(v)
	}
	v.key('\r', len(rs))
	if !strings.Contains(v.frame(rs[1:], 80, 10, false), "Public key") || v.sel != 14 {
		t.Fatal(v)
	}
	v.key('p', len(rs))
	if !strings.Contains(v.frame(rs, 80, 10, false), "No path samples") {
		t.Fatal(v)
	}
	v.frame(rs[:1], 40, 6, true)
	if v.mode != "" || v.sel != 0 {
		t.Fatal(v)
	}
	for _, w := range []int{32, 48, 80, 140} {
		for _, l := range strings.Split(strings.TrimPrefix(v.frame(rs, w, 10, false), "\033[H"), "\r\n") {
			if len(l) > w+3 {
				t.Fatal(w, l)
			}
		}
	}
	if !strings.Contains(v.frame(nil, 80, 20, false), "No running") {
		t.Fatal("missing empty state")
	}
}
func TestRates(t *testing.T) {
	a := []row{{id: "a", peer: &Peer{RX: 1024}}}
	b := []row{{id: "a", peer: &Peer{RX: 3072}}}
	if !strings.Contains(rates(a, b, 2*time.Second), "1.0 KiB/s") || rates(b, a, time.Second) != "" {
		t.Fatal("counter reset")
	}
}
func TestConfig(t *testing.T) {
	f := filepath.Join(t.TempDir(), "test.conf")
	if create(f, "[Interface]\nPQIdentity = fixture\n") != nil || create(f, "") == nil {
		t.Fatal("exclusive create")
	}
	key := strings.Repeat("a", 64)
	add := []string{"add", f, key, "192.0.2.1/32", "[::1]:1"}
	if editPeer(add, "fixture") != nil || editPeer(add, "fixture") == nil {
		t.Fatal("duplicate")
	}
	add[2] = strings.Repeat("b", 64)
	if editPeer(add, "fixture") == nil {
		t.Fatal("duplicate prefix")
	}
	add[3] = "192.0.2.2/32"
	if editPeer(add, "fixture") != nil {
		t.Fatal("second peer")
	}
	if changePeer([]string{"remove", f, key}) != nil {
		t.Fatal("remove")
	}
	b, _ := os.ReadFile(f)
	if strings.Contains(string(b), key) || !strings.Contains(string(b), add[2]) || !strings.Contains(string(b), "PQIdentity") {
		t.Fatal("wrong peer removed")
	}
	if e := cli([]string{"show", "../bad"}); e == nil {
		t.Fatal("unsafe interface")
	}
}

func TestManagedStatus(t *testing.T) {
	port := "listen_port=42100\n"
	local := "local_public_key=" + strings.Repeat("2", 64) + "\n"
	peer := "public_key=" + strings.Repeat("1", 64) + "\n"
	end := "errno=0\n\n"
	var s Tunnel
	if e := parse(strings.NewReader(port+local+peer+end), &s); e != nil || len(s.Peers) != 1 || s.Peers[0].Key != strings.Repeat("1", 64) {
		t.Fatalf("managed status: %v %v", s, e)
	}
	for _, bad := range []string{local + port, port + local + local, port + peer + local, port + "local_public_key=x\n"} {
		if parse(strings.NewReader(bad+end), &Tunnel{}) == nil {
			t.Error("invalid local key accepted")
		}
	}
}
