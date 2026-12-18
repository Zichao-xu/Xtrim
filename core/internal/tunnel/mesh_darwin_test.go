package tunnel

import (
	"os"
	"os/exec"
	"path/filepath"
	"testing"
)

func TestMeshRoster(t *testing.T) {
	const h = "Signed members (availability not checked)\n"
	pair := parseMeshPair(h + "10.1.2.1  peer\n10.1.2.2  self\n")
	if pair == nil || pair.Peer != "10.1.2.1" || pair.Local != "10.1.2.2" {
		t.Fatal(pair)
	}
	for _, bad := range []string{"", "10.1.2.1 peer\n10.1.2.1 self", "10.1.2.2 peer\n10.1.2.1 peer", "10.0.0.1 self\n8.8.8.8 peer", "10.1.2.1 peer\n10.1.2.2 self\n10.1.2.3 peer"} {
		if parseMeshPair(h+bad) != nil {
			t.Fatal(bad)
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
	m := &darwinManager{bindWatch: newBindWatchdog(), configDir: dir, axisDir: filepath.Join(dir, "AXIS test"), logf: t.Logf}
	m.SetAXISSettingsPath(filepath.Join(dir, "axis.json"))
	info := m.AXISInfo()
	if !info.Configured || info.Route != "home" || info.Mesh == nil || info.NeedsPairing {
		t.Fatal(info)
	}
	if err := m.SetAXISRoute("exit"); err != nil {
		t.Fatal(err)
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
