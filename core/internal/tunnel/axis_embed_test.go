//go:build axis_embed

package tunnel

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// 用内置的真实 axis-tun 检查：它接受 buildAXISConf 生成的配置，且拒绝坏配置时原因能带回来。
// 非 root 时 axis-tun 解析完配置后会在建 utun 时失败，这正好说明解析已经通过。
func TestRealAXISAcceptsGeneratedConf(t *testing.T) {
	if os.Geteuid() == 0 {
		t.Skip("root 下会真的建 utun，这里只测解析")
	}
	dir := t.TempDir()
	m := &darwinManager{axisDir: dir}
	bin, err := m.installAXISBinary()
	if err != nil {
		t.Fatal(err)
	}
	p, ap := parseTestAXIS(t)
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
		t.Logf("note: failed after parsing with: %v", err)
	}

	broken := filepath.Join(dir, "bad.conf")
	_ = writePrivateFile(broken, []byte("[Interface]\nAddress = 10.0.0.1/32\nBogus = 1\n"))
	if _, err := startAXIS(bin, broken, dir, 5*time.Second, nil); err == nil || !strings.Contains(err.Error(), "cannot parse") {
		t.Fatalf("bad conf must fail with axis-tun's reason, got %v", err)
	}
}
