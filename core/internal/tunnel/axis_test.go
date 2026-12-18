package tunnel

import (
	"strings"
	"testing"

	"github.com/wgsense/core/internal/config"
)

// 测试用的假密钥，不是任何真实设备的。
const (
	testPriv = "yAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBmk="
	testPub  = "xTIBA5rboUvnH4htodjb6e697QjLERt1NAB4mZqp8Dg="
)

var testAXISConf = `[Interface]
PQIdentity = ` + strings.Repeat("a", 15040) + `
Address = 10.0.0.2/32, fd00::2/128
DNS = 10.0.0.1
MTU = 1400
ListenPort = 51830
Table = auto
PostUp = echo hi
Lanes = 2
Workers = 0
Duplicate = off   # 不发重复包

[Peer]
PQPeer = ` + strings.Repeat("b", 19560) + `
PublicKey = ` + testPub + `
Endpoint = vpn.example.net:51830, 198.51.100.7:51830
Endpoint = [2001:db8::1]:51830
AllowedIPs = 0.0.0.0/0
PersistentKeepalive = 25
`

func parseTestAXIS(t *testing.T) (*config.Profile, axisProfile) {
	t.Helper()
	p, err := config.Parse(strings.NewReader(testAXISConf), "t")
	if err != nil {
		t.Fatal(err)
	}
	ap := parseAXISProfile(testAXISConf)
	if err := checkAXISProfile(p, ap); err != nil {
		t.Fatal(err)
	}
	return p, ap
}

func TestParseAXISProfileCollectsAllPaths(t *testing.T) {
	_, ap := parseTestAXIS(t)
	want := []string{"vpn.example.net:51830", "198.51.100.7:51830", "[2001:db8::1]:51830"}
	if len(ap.Endpoints) != 1 || strings.Join(ap.Endpoints[0], " ") != strings.Join(want, " ") {
		t.Fatalf("endpoints = %v, want %v", ap.Endpoints, want)
	}
	if ap.Lanes != "2" || ap.Workers != "0" || ap.Duplicate != "off" {
		t.Fatalf("axis keys = %+v", ap)
	}
}

func TestBuildAXISConfLeavesRoutingToXtrim(t *testing.T) {
	p, ap := parseTestAXIS(t)
	p.Peers[0].AllowedIPs = ensureAllowedIPv6(p.Peers[0].AllowedIPs)
	conf := buildAXISConf(p, ap, [][]string{{"203.0.113.9:51830", "198.51.100.7:51830"}}, AXISDataPathUserspace)
	for _, want := range []string{
		"PQIdentity = " + p.Interface.PQIdentity, "PQPeer = " + p.Peers[0].PQPeer,
		"ListenPort = 51830",
		"Table = off",
		"Lanes = 2", "Workers = 0", "Duplicate = off",
		"PublicKey = " + testPub,
		"Endpoint = 203.0.113.9:51830, 198.51.100.7:51830",
		"AllowedIPs = 0.0.0.0/0, ::/0",
		"PersistentKeepalive = 25",
	} {
		if !strings.Contains(conf, want+"\n") {
			t.Errorf("conf 缺少 %q:\n%s", want, conf)
		}
	}
	// axis-tun 遇到不认识的键会拒绝启动；地址、DNS、MTU、钩子归 Xtrim。
	for _, banned := range []string{"Address", "DNS", "MTU", "PostUp", "Table = auto", "vpn.example.net", "DataPath"} {
		if strings.Contains(conf, banned) {
			t.Errorf("conf 不应包含 %q:\n%s", banned, conf)
		}
	}
	// 生成的每一行都是 axis-tun 的 load_conf 认识的键
	allowed := map[string]bool{"PQIdentity": true, "PQPeer": true, "ListenPort": true, "Table": true, "Lanes": true, "Workers": true,
		"Duplicate": true, "PublicKey": true, "PresharedKey": true, "Endpoint": true, "AllowedIPs": true, "PersistentKeepalive": true}
	for _, line := range strings.Split(conf, "\n") {
		line = strings.TrimSpace(line)
		if line == "" || line[0] == '#' || line[0] == '[' {
			continue
		}
		key, _, _ := strings.Cut(line, "=")
		if !allowed[strings.TrimSpace(key)] {
			t.Errorf("axis-tun 不认识的键: %q", line)
		}
	}
}

func TestCheckAXISProfileRejectsIncomplete(t *testing.T) {
	raw := "[Interface]\nPrivateKey = " + testPriv + "\n"
	p, _ := config.Parse(strings.NewReader(raw), "t")
	if checkAXISProfile(p, parseAXISProfile(raw)) == nil {
		t.Fatal("没有 [Peer] 的配置必须拒绝")
	}
}

func TestIsAXISService(t *testing.T) {
	if !IsAXISService(AXISService) || IsAXISService("default") || IsAXISService("axis") {
		t.Fatal("IsAXISService 判断错误")
	}
}

// axis-tun 的 UAPI get=1 回复（取自 axis-tun.c uapi_get 的格式）。
const testAXISUAPI = `listen_port=51830
public_key=c53201039adba14be71f886da1d8dbebbd3a42cbc8b11b758007989a9a8f0e38
protocol_version=247
endpoint=203.0.113.9:51830
last_handshake_time_sec=1765700000
last_handshake_time_nsec=12
tx_bytes=1000
rx_bytes=2000
persistent_keepalive_interval=25
allowed_ip=0.0.0.0/0
allowed_ip=::/0
path_endpoint=203.0.113.9:51830
path_state=up
path_rtt_usec=31250
path_endpoint=[2001:db8::1]:51830
path_state=down
path_rtt_usec=0
`

func TestParseUAPIStatsAXIS(t *testing.T) {
	st := parseUAPIStats(testAXISUAPI)
	if st.LastHandshakeUnix != 1765700000 || st.PeerTxBytes != 1000 || st.PeerRxBytes != 2000 || st.ProtocolVersion != 247 {
		t.Fatalf("stats = %+v", st)
	}
	if len(st.Paths) != 2 || st.Paths[0] != (PathStat{"203.0.113.9:51830", "up", 31250}) ||
		st.Paths[1] != (PathStat{"[2001:db8::1]:51830", "down", 0}) {
		t.Fatalf("paths = %+v", st.Paths)
	}
	if !uapiHandshakeDone(testAXISUAPI) {
		t.Fatal("handshake should be done")
	}
}

func TestParseUAPIStatsWireGuardUnchanged(t *testing.T) {
	ipc := "private_key=00\npublic_key=11\nlast_handshake_time_sec=0\ntx_bytes=5\nrx_bytes=7\n"
	st := parseUAPIStats(ipc)
	if st.LastHandshakeUnix != 0 || st.PeerTxBytes != 5 || st.PeerRxBytes != 7 || len(st.Paths) != 0 {
		t.Fatalf("stats = %+v", st)
	}
	if uapiHandshakeDone(ipc) {
		t.Fatal("no handshake yet")
	}
}

func TestParseAXISReadyLine(t *testing.T) {
	iface, ok := parseAXISReadyLine("axis-tun: utun7, 1 peer(s), aead aes-gcm, udp :51830, 1 lane(s), 2 crypto worker(s), tun offload off, udp gro off, under load above 1000 handshake msgs/s\n")
	if !ok || iface != "utun7" {
		t.Fatalf("got %q %v", iface, ok)
	}
	for _, line := range []string{"axis-tun: route 10.0.0.0/8 not added (exists?)", "axis-tun: /x/axis0.conf:3: DNS is left to whoever brings the interface up"} {
		if _, ok := parseAXISReadyLine(line); ok {
			t.Fatalf("not a ready line: %q", line)
		}
	}
}

func TestDetectProfileKind(t *testing.T) {
	hexKey := "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
	wg := "[Interface]\nPrivateKey = " + testPriv + "\nAddress = 10.0.0.2/32\nDNS = 10.0.0.1\n\n[Peer]\nPublicKey = " + testPub + "\nEndpoint = vpn.example.net:51820\nAllowedIPs = 0.0.0.0/0, ::/0\n"
	cases := []struct {
		name, content, want string
	}{
		{"plain WireGuard", wg, ProfileKindWireGuard},
		{"hex private key", strings.Replace(wg, testPriv, hexKey, 1), ProfileKindAXIS},
		{"hex peer key", strings.Replace(wg, testPub, hexKey, 1), ProfileKindAXIS},
		{"AXIS interface key", strings.Replace(wg, "DNS = 10.0.0.1\n", "DNS = 10.0.0.1\nDuplicate = off\n", 1), ProfileKindAXIS},
		{"DataPath marker", strings.Replace(wg, "[Peer]", "DataPath = userspace\n\n[Peer]", 1), ProfileKindAXIS},
		{"two paths on one line", strings.Replace(wg, "vpn.example.net:51820", "vpn.example.net:51820, 198.51.100.7:51820", 1), ProfileKindAXIS},
		{"two Endpoint lines", strings.Replace(wg, "Endpoint = vpn.example.net:51820\n", "Endpoint = vpn.example.net:51820\nEndpoint = 198.51.100.7:51820\n", 1), ProfileKindAXIS},
		{"one endpoint each on two peers", wg + "\n[Peer]\nPublicKey = " + testPub + "\nEndpoint = 198.51.100.7:51820\nAllowedIPs = 10.9.0.0/24\n", ProfileKindWireGuard},
		{"commented AXIS key", strings.Replace(wg, "[Peer]", "# Lanes = 2\n[Peer]", 1), ProfileKindWireGuard},
		{"full AXIS sample", testAXISConf, ProfileKindAXIS},
	}
	for _, c := range cases {
		if got := DetectProfileKind(c.content); got != c.want {
			t.Errorf("%s: got %s, want %s", c.name, got, c.want)
		}
	}
}

func TestForeignAXISTunnels(t *testing.T) {
	ps := `    1 /sbin/launchd
  321 /usr/local/sbin/axis-tun -k /usr/local/etc/axis/a.key -K PUB@host:51830=10.0.0.1/32 -a 10.0.0.2 -P 10.0.0.1
  400 /Library/Application Support/WgSense/axis/axis-tun -f /Library/Application Support/WgSense/axis/axis0.conf
  401 axis-tun show utun6
  404 axis-tun init home
  405 axis-tun pair home card output
  406 axis-tun pq-import home card output
  407 axis-tun fingerprint card
  402 /usr/bin/vim axis-tun.c
  403 /bin/sh /tmp/x/axis-tun -f /dev/null
`
	got := foreignAXISTunnels(ps, map[int]bool{400: true, 403: true})
	if len(got) != 1 || !strings.Contains(got[0], "pid 321") {
		t.Fatalf("got %v, want only the launchd axis-tun", got)
	}
	// 路径带空格的 axis-tun 也认得出来；一次性子命令不算
	got = foreignAXISTunnels(ps, map[int]bool{321: true, 403: true})
	if len(got) != 1 || !strings.Contains(got[0], "pid 400") {
		t.Fatalf("got %v, want the axis-tun under a path with spaces", got)
	}
	if len(foreignAXISTunnels(ps, map[int]bool{321: true, 400: true, 403: true})) != 0 {
		t.Fatal("skipped pids must not be reported")
	}
}

func TestBuildAXISConfDataPath(t *testing.T) {
	p, ap := parseTestAXIS(t)
	eps := [][]string{{"203.0.113.9:51830"}}
	if strings.Contains(buildAXISConf(p, ap, eps, AXISDataPathUserspace), "DataPath") {
		t.Fatal("userspace must not write DataPath")
	}
	if !strings.Contains(buildAXISConf(p, ap, eps, AXISDataPathKernel), "\nDataPath = kernel\n") {
		t.Fatal("kernel must write DataPath = kernel")
	}
}

func TestParseAXISReadyLineKernel(t *testing.T) {
	iface, ok := parseAXISReadyLine("axis-tun: axis0 on the kernel data path (D011), 1 peer(s), udp :51820")
	if !ok || iface != "axis0" {
		t.Fatalf("got %q %v", iface, ok)
	}
}

func TestAXISVersionNumber(t *testing.T) {
	if axisVersionNumber("v4") != 4 || axisVersionNumber("v5\n") != 5 || axisVersionNumber("") != 0 {
		t.Fatal("version parsing")
	}
}
