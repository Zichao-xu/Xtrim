//go:build axis_embed

package tunnel

import (
	"context"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/wgsense/core/internal/config"
	"github.com/wgsense/core/internal/engineupdate"
)

// 用内置的真实 axis-tun 检查：它接受 buildAXISConf 生成的配置，且拒绝坏配置时原因能带回来。
// 非 root 时 axis-tun 解析完配置后会在建 utun 时失败，这正好说明解析已经通过。
func TestRealAXISAcceptsGeneratedConf(t *testing.T) {
	if os.Geteuid() == 0 {
		t.Skip("root 下会真的建 utun，这里只测解析")
	}
	dir := t.TempDir()
	m := &darwinManager{axisDir: dir}
	bin, err := m.installAXISBinary(axisEmbedded())
	if err != nil {
		t.Fatal(err)
	}
	run := func(args ...string) string {
		c := exec.Command(bin, args...)
		c.Dir = dir
		out, err := c.Output()
		if err != nil {
			t.Fatalf("%s: %v", args[0], err)
		}
		return string(out)
	}
	run("init", "local")
	run("init", "remote")
	run("pair", "local", "remote.pub", "pair")
	fields := strings.Fields(run("pq-import", "local", "remote.pub", "pair"))
	id, err := os.ReadFile(filepath.Join(dir, "local"))
	if err != nil {
		t.Fatal(err)
	}
	raw := string(id) + "\nAddress = 192.0.2.1/32\n[Peer]\nPublicKey = " + fields[0] + "\nPQPeer = " + fields[1] + fields[2] + "\nEndpoint = 127.0.0.1:51830\nAllowedIPs = 0.0.0.0/0\n"
	p, err := config.Parse(strings.NewReader(raw), "test")
	if err != nil {
		t.Fatal(err)
	}
	ap := parseAXISProfile(raw)
	if err := checkAXISProfile(p, ap); err != nil {
		t.Fatal(err)
	}
	p.Peers[0].AllowedIPs = ensureAllowedIPv6(p.Peers[0].AllowedIPs)
	conf := filepath.Join(dir, "axis0.conf")
	if err := writePrivateFile(conf, []byte(buildAXISConf(p, ap, [][]string{{"127.0.0.1:51830", "127.0.0.2:51830"}}, AXISDataPathUserspace))); err != nil {
		t.Fatal(err)
	}
	_, err = startAXIS(bin, conf, dir, 5*time.Second, t.Logf)
	if err == nil {
		t.Fatal("non-root axis-tun cannot open utun")
	}
	for _, bad := range []string{"cannot parse", "needs [Interface]", "cannot resolve", "is left to whoever"} {
		if strings.Contains(err.Error(), bad) {
			t.Fatalf("axis-tun rejected the generated conf: %v", err)
		}
	}
	if !strings.Contains(err.Error(), "utun") && !strings.Contains(err.Error(), "Operation not permitted") {
		t.Fatalf("failed after parsing with: %v", err)
	}

	broken := filepath.Join(dir, "bad.conf")
	_ = writePrivateFile(broken, []byte("[Interface]\nAddress = 10.0.0.1/32\nBogus = 1\n"))
	if _, err := startAXIS(bin, broken, dir, 5*time.Second, nil); err == nil || !strings.Contains(err.Error(), "invalid configuration or PQ pairing") {
		t.Fatalf("bad conf must fail with axis-tun's reason, got %v", err)
	}
}

// Run explicitly on an isolated Mac. Point-to-point routes disappear with
// the two temporary utuns. TTL 1 prevents forwarding beyond the receiving end.
func TestAXISLoopbackV8(t *testing.T) {
	if os.Geteuid() != 0 || os.Getenv("AXIS_LOOPBACK_TEST") != "1" {
		t.Skip("opt-in utun test")
	}
	dir := t.TempDir()
	a, b := &darwinManager{axisDir: filepath.Join(dir, "a"), logf: t.Logf}, &darwinManager{axisDir: filepath.Join(dir, "b"), logf: t.Logf}
	bin, err := a.installAXISBinary(axisEmbedded())
	if err != nil {
		t.Fatal(err)
	}
	run := func(args ...string) string {
		c := exec.Command(bin, args...)
		c.Dir = dir
		out, err := c.Output()
		if err != nil {
			t.Fatalf("%s: %v", args[0], err)
		}
		return string(out)
	}
	run("init", "one")
	run("init", "two")
	run("pair", "one", "two.pub", "pair")
	setup := func(m *darwinManager, me, other, port, dst, net string) {
		fields := strings.Fields(run("pq-import", me, other+".pub", "pair"))
		id, err := os.ReadFile(filepath.Join(dir, me))
		if err != nil {
			t.Fatal(err)
		}
		raw := string(id) + "\nAddress = " + net + ".1/32\nListenPort = " + port + "\n[Peer]\nPublicKey = " + fields[0] + "\nPQPeer = " + fields[1] + fields[2] + "\nEndpoint = 127.0.0.1:" + dst + "\nAllowedIPs = 192.0.2.0/24, 198.51.100.0/24\nPersistentKeepalive = 1\n"
		p, err := config.Parse(strings.NewReader(raw), "test")
		if err != nil {
			t.Fatal(err)
		}
		ap := parseAXISProfile(raw)
		if err := checkAXISProfile(p, ap); err != nil {
			t.Fatal(err)
		}
		if err := m.startAXIS(p, ap, ap.Endpoints); err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() { m.axis.stop(2 * time.Second) })
		if out, err := exec.Command("/sbin/ifconfig", m.tunName, "inet", net+".1", net+".2", "netmask", "255.255.255.255", "up").CombinedOutput(); err != nil {
			t.Fatalf("%v: %s", err, out)
		}
	}
	// Exercise the live signed update with a disposable store. The baseline
	// slot is simulated only when explicitly testing the first published feed.
	if want := os.Getenv("AXIS_TEST_FEED"); want != "" {
		base := axisEmbeddedVersion()
		if want == base {
			base = "v7"
		}
		a.updates = engineupdate.New(a.axisDir, base)
		a.updates.Check(context.Background())
		if s := a.updates.Status(); s.Pending != want {
			t.Fatalf("live feed: %+v", s)
		}
	}
	if os.Getenv("AXIS_TEST_KERNEL") == "1" {
		a.axisSettings.DataPath = AXISDataPathKernel
	}
	setup(a, "one", "two", "52481", "52482", "192.0.2")
	if a.updates != nil {
		s := a.updates.Status()
		if s.State != "installed" || s.Current != os.Getenv("AXIS_TEST_FEED") {
			t.Fatalf("activation: %+v", s)
		}
		t.Logf("live feed activated: %+v", s)
	}
	setup(b, "two", "one", "52482", "52481", "198.51.100")
	for i := 0; i < 8; i++ {
		for _, addr := range []string{"192.0.2.2", "198.51.100.2"} {
			_ = exec.Command("/sbin/ping", "-n", "-m", "1", "-c", "1", "-W", "100", addr).Run()
		}
		time.Sleep(300 * time.Millisecond)
		ok := true
		for _, m := range []*darwinManager{a, b} {
			raw, err := m.axis.uapiGet()
			if err != nil {
				t.Fatal(err)
			}
			st := parseUAPIStats(raw)
			t.Log(m.tunName, st.ProtocolVersion, st.LastHandshakeUnix, st.PeerTxBytes, st.PeerRxBytes)
			ok = ok && st.ProtocolVersion == 247 && st.LastHandshakeUnix > 0 && st.PeerTxBytes > 0 && st.PeerRxBytes > 0
		}
		if ok {
			return
		}
	}
	t.Fatal("missing bidirectional traffic")
}
