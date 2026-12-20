package tunnel

import (
	"encoding/json"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
)

func TestMeshRoster(t *testing.T) {
	r := MeshRoster{Format: 7, Network: strings.Repeat("a", 64)}
	for i := 1; i <= 101; i++ {
		r.Members = append(r.Members, MeshMember{ID: fmt.Sprintf("%064x", i), IP: fmt.Sprintf("10.1.2.%d", i), Name: "repeated", Exit: i <= 50, Self: i == 101})
	}
	parse := func() *MeshRoster { b, _ := json.Marshal(r); return parseRoster(b) }
	a := parse()
	if a == nil || a.Local != "10.1.2.101" || len(a.Members) != 101 {
		t.Fatal(a)
	}
	for i, n := range a.Members {
		selected, ok := a.selection(n.Route)
		if ok != (i < 50) || (ok && selected.ID != n.ID) {
			t.Fatal(i)
		}
	}
	route := a.Members[0].Route
	r.Members[0], r.Members[60] = r.Members[60], r.Members[0]
	b := parse()
	target, ok := b.selection(route)
	if !ok || target.ID != a.Members[0].ID {
		t.Fatal("selection changed")
	}
	b.observe("listen_port=1\nlocal_public_key=x\npublic_key=" + target.ID + "\nlast_handshake_time_sec=10\nrx_bytes=45\npublic_key=" + b.Members[1].ID + "\ntx_bytes=12\n")
	if target.Handshake != 10 || target.Rx != 45 || target.Tx != 0 || b.Members[1].Tx != 12 {
		t.Fatal("cross-peer data")
	}
	r.Members[60].Exit = false
	if _, ok := parse().selection(route); ok {
		t.Fatal("revoked exit")
	}
	r.Members[60].Exit = true
	r.Network = strings.Repeat("b", 64)
	if _, ok := parse().selection(route); ok {
		t.Fatal("foreign network")
	}
	r.Members[1].IP = r.Members[2].IP
	if parse() != nil {
		t.Fatal("duplicate address")
	}
	r.Members[1].IP = "8.8.8.8"
	if parse() != nil {
		t.Fatal("public address")
	}
	r.Members = []MeshMember{a.Members[0], a.Members[100]}
	if parse() == nil {
		t.Fatal("format 7 pair")
	}
	for _, format := range []int{4, 5, 6} {
		r.Format = format
		if parse() != nil {
			t.Fatalf("accepted format %d", format)
		}
	}
}
func TestRoutePreservesDataPath(t *testing.T) {
	path := filepath.Join(t.TempDir(), "settings")
	m := &darwinManager{}
	m.SetAXISSettingsPath(path)
	if err := m.saveAXISSettings(func(s *AXISSettings) { s.Route = "exit"; s.DataPath = "kernel" }); err != nil {
		t.Fatal(err)
	}
	m.SetAXISSettingsPath(path)
	if m.axisSettings.Route != "exit" || m.axisDataPath() != "kernel" {
		t.Fatal(m.axisSettings)
	}
	if m.SetAXISRoute("invalid") == nil {
		t.Fatal("invalid route")
	}
}

func TestLinkedMeshIntegration(t *testing.T) {
	if os.Getenv("XTRIM_TEST_LINKED_MESH") != "1" || os.Geteuid() != 0 {
		t.Skip("requires an enrolled test pair")
	}
	dir := t.TempDir()
	m := &darwinManager{configDir: dir, axisDir: filepath.Join(dir, "AXIS test"), logf: t.Logf}
	m.SetAXISSettingsPath(filepath.Join(dir, "axis.json"))
	info := m.AXISInfo()
	if !info.Configured || info.Route != "home" || info.Mesh == nil || info.NeedsPairing {
		t.Fatal(info)
	}
	for _, n := range info.Mesh.Members {
		if !n.Self {
			info.Mesh.Peer = n.IP
			break
		}
	}
	if err := m.SetAXISRoute("home"); err != nil {
		t.Fatal(err)
	}
	if err := m.Connect(AXISService); err != nil {
		t.Fatal(err)
	}
	defer m.Disconnect(AXISService)
	if out, err := exec.Command("/sbin/ping", "-n", "-c", "2", "-W", "1500", "-t", "4", "-S", info.Mesh.Local, info.Mesh.Peer).CombinedOutput(); err != nil {
		t.Fatal(err, string(out))
	}
	stats, err := m.RuntimeStats(AXISService)
	if err != nil || stats.ProtocolVersion != 247 || stats.PeerRxBytes == 0 || stats.LastHandshakeUnix == 0 || len(stats.Paths) == 0 {
		t.Fatal(stats, err)
	}
	t.Logf("handshake received, RX %d TX %d", stats.PeerRxBytes, stats.PeerTxBytes)
	if m.AXISInfo().Mesh == nil {
		t.Fatal("missing roster while running")
	}
}

func TestMeshReadyAfterDiscovery(t *testing.T) {
	r := MeshRoster{Members: []MeshMember{{ID: "a"}, {ID: "b"}}}
	first := "listen_port=1\nlocal_public_key=x\n"
	peer := first + "public_key=a\nprotocol_version=247\nlast_handshake_time_sec=1\n"
	if r.ready(first, nil) || r.ready(strings.Replace(peer, "247", "246", 1), nil) || !r.ready(peer, nil) || r.ready(peer, &r.Members[1]) || !r.ready(peer, &r.Members[0]) {
		t.Fatal("wrong handshake readiness")
	}
}
