package tunnel

// AXIS 出口：axis-tun 子进程，不嵌进 daemon 进程。AXIS 是内核态驱动的项目（各平台数据面以内核为主线，
// macOS 是内核扩展，由 axis-tun 以 DataPath = kernel 驱动）。数据面可在 AXIS 页切换：内核态写 DataPath = kernel
// （需要内核扩展已加载、axis-tun ≥ v8，内核态的 UAPI 套接字从 v5 起才有），用户态是后备。Xtrim 照 WireGuard 的分工管它：
//   - 配置由 Xtrim 生成：wg-quick 格式、Table = off、不写 Address，axis-tun 只建 utun、
//     不加路由也不配地址；地址、路由、DNS、IPv6 和出站拦截仍由 Xtrim 负责，与 WireGuard 相同；
//   - 状态从 axis-tun 的 UAPI 套接字读（get=1，键与 wireguard-go 相同，另有每条路径的状态）；
//   - 不支持 set=1：配置变了就重启子进程；
//   - 网络切换由 AXIS 自己的多路径处理，不套用 rebind_darwin.go 的重建 bind。
//
// AXIS 与 WireGuard 不互通，需要 AXIS 服务端。AXIS 配置单独放在配置目录的 axis/ 子目录，
// 原有 WireGuard 配置不受影响。AXIS 线上协议为 247、可能变化，界面上标为实验性。

import (
	"bufio"
	"fmt"
	"regexp"
	"strconv"
	"strings"

	"github.com/wgsense/core/internal/config"
)

const (
	// AXISProfileDir 是 AXIS 配置在配置目录下的子目录。
	AXISProfileDir = "axis"
	// AXISService 是 AXIS 出口使用的服务名：axis/ 下的 default.conf（当前选用的 AXIS 配置）。
	AXISService = AXISProfileDir + "/default"
	// AXISUAPIDir 是 axis-tun 放 UAPI 套接字的目录（root 专属）。
	AXISUAPIDir = "/var/run/axis"
)

// IsAXISService 判断服务名是否指 AXIS 配置。
func IsAXISService(service string) bool {
	return strings.HasPrefix(service, AXISProfileDir+"/")
}

// axisProfile 是 AXIS 配置里 config.Profile 装不下的部分。
type axisProfile struct {
	// Lanes / Workers / Duplicate 是 AXIS 自己的 [Interface] 键，原样转给 axis-tun。
	Lanes, Workers, Duplicate string
	// Endpoints 按 [Peer] 顺序：每个 peer 的全部 Endpoint（多个即多条路径）。
	Endpoints [][]string
}

// parseAXISProfile 读 AXIS 独有的键。Endpoint 可以逗号分隔，也可以写多行，都算路径。
func parseAXISProfile(raw string) axisProfile {
	var ap axisProfile
	section := ""
	sc := bufio.NewScanner(strings.NewReader(raw))
	for sc.Scan() {
		line := sc.Text()
		if i := strings.IndexAny(line, "#;"); i >= 0 {
			line = line[:i]
		}
		line = strings.TrimSpace(line)
		if line == "" {
			continue
		}
		if line[0] == '[' && line[len(line)-1] == ']' {
			section = strings.ToLower(strings.Trim(line, "[]"))
			if section == "peer" {
				ap.Endpoints = append(ap.Endpoints, nil)
			}
			continue
		}
		key, val, ok := strings.Cut(line, "=")
		if !ok {
			continue
		}
		key, val = strings.ToLower(strings.TrimSpace(key)), strings.TrimSpace(val)
		switch {
		case section == "interface" && key == "lanes":
			ap.Lanes = val
		case section == "interface" && key == "workers":
			ap.Workers = val
		case section == "interface" && key == "duplicate":
			ap.Duplicate = val
		case section == "peer" && key == "endpoint" && len(ap.Endpoints) > 0:
			last := len(ap.Endpoints) - 1
			ap.Endpoints[last] = append(ap.Endpoints[last], splitList(val)...)
		}
	}
	return ap
}

// 配置种类：AXIS 与 WireGuard 的配置都放在同一个配置目录里，按内容自动识别。
const (
	ProfileKindWireGuard = "wireguard"
	ProfileKindAXIS      = "axis"
)

// DetectProfileKind 按内容识别配置种类。出现任一 AXIS 独有的写法即为 AXIS：
//   - 密钥是 64 位十六进制（AXIS 密钥文件的格式；WireGuard 只认 44 字符 base64）；
//   - [Interface] 里有 Lanes / Workers / Duplicate / DataPath；
//   - 一个 [Peer] 有多个 Endpoint（多条路径）。
//
// 其余按 WireGuard 处理。只用 base64 密钥、单路径、没有 AXIS 键的 AXIS 配置与 WireGuard 无从区分，
// 加一行 DataPath = userspace（或 kernel）即可让它被认成 AXIS。App 端（ProfileKind.swift）用同一套规则。
func DetectProfileKind(content string) string {
	section := ""
	peerEndpoints := 0
	sc := bufio.NewScanner(strings.NewReader(content))
	for sc.Scan() {
		line := sc.Text()
		if i := strings.IndexAny(line, "#;"); i >= 0 {
			line = line[:i]
		}
		line = strings.TrimSpace(line)
		if line == "" {
			continue
		}
		if line[0] == '[' && line[len(line)-1] == ']' {
			section = strings.ToLower(strings.Trim(line, "[]"))
			peerEndpoints = 0
			continue
		}
		key, val, ok := strings.Cut(line, "=")
		if !ok {
			continue
		}
		key, val = strings.ToLower(strings.TrimSpace(key)), strings.TrimSpace(val)
		switch key {
		case "pqidentity", "pqpeer":
			return ProfileKindAXIS
		case "privatekey", "publickey", "presharedkey":
			if isHexKey(val) {
				return ProfileKindAXIS
			}
		case "lanes", "workers", "duplicate", "datapath":
			if section == "interface" {
				return ProfileKindAXIS
			}
		case "endpoint":
			if section == "peer" {
				peerEndpoints += len(splitList(val))
				if peerEndpoints > 1 {
					return ProfileKindAXIS
				}
			}
		}
	}
	return ProfileKindWireGuard
}

func isHexKey(v string) bool {
	if len(v) != 64 {
		return false
	}
	for _, c := range v {
		if !(c >= '0' && c <= '9' || c >= 'a' && c <= 'f' || c >= 'A' && c <= 'F') {
			return false
		}
	}
	return true
}

// ProfileEndpoints 列出配置里所有 [Peer] 的 Endpoint（host:port）；AXIS 的多条路径都算。
// WireGuard 配置同样适用（每个 peer 一条）。
func ProfileEndpoints(content string) []string {
	var out []string
	for _, eps := range parseAXISProfile(content).Endpoints {
		out = append(out, eps...)
	}
	return out
}

func splitList(v string) []string {
	var out []string
	for _, s := range strings.FieldsFunc(v, func(r rune) bool { return r == ',' || r == ' ' || r == '\t' }) {
		if s = strings.TrimSpace(s); s != "" {
			out = append(out, s)
		}
	}
	return out
}

// checkAXISProfile 在启动子进程前拦下不完整的配置。
func checkAXISProfile(p *config.Profile, ap axisProfile) error {
	if err := config.ValidateAXIS(p); err != nil {
		return err
	}
	if len(ap.Endpoints) != len(p.Peers) {
		return fmt.Errorf("[Peer] 数量不一致（%d / %d）", len(ap.Endpoints), len(p.Peers))
	}
	for i, peer := range p.Peers {
		if peer.PublicKey == "" {
			return fmt.Errorf("第 %d 个 [Peer] 缺少 PublicKey", i+1)
		}
	}
	return nil
}

// buildAXISConf 生成交给 axis-tun -f 的配置。只写 axis-tun 认识的键（它遇到不认识的键会拒绝启动）：
// Table = off、不写 Address / DNS / MTU，路由与地址归 Xtrim。endpoints 是已解析成 IP 的路径，
// 与 profile.Peers 一一对应；AllowedIPs 取 profile（全局隧道已补上 ::/0）。
// AXIS 数据面：内核（macOS 内核扩展，由 axis-tun 以 DataPath = kernel 驱动）或用户态后备。
const (
	AXISDataPathUserspace = "userspace"
	AXISDataPathKernel    = "kernel"
)

func buildAXISConf(p *config.Profile, ap axisProfile, endpoints [][]string, dataPath string) string {
	var b strings.Builder
	b.WriteString("# generated by Xtrim for this connection; edit the AXIS profile in Xtrim instead\n")
	b.WriteString("[Interface]\n")
	b.WriteString("PQIdentity = " + p.Interface.PQIdentity + "\n")
	if p.Interface.ListenPort > 0 {
		b.WriteString("ListenPort = " + strconv.Itoa(p.Interface.ListenPort) + "\n")
	}
	b.WriteString("Table = off\n")
	if dataPath == AXISDataPathKernel {
		b.WriteString("DataPath = kernel\n")
	}
	if ap.Lanes != "" {
		b.WriteString("Lanes = " + ap.Lanes + "\n")
	}
	if ap.Workers != "" {
		b.WriteString("Workers = " + ap.Workers + "\n")
	}
	if ap.Duplicate != "" {
		b.WriteString("Duplicate = " + ap.Duplicate + "\n")
	}
	for i, peer := range p.Peers {
		b.WriteString("\n[Peer]\n")
		b.WriteString("PublicKey = " + peer.PublicKey + "\n")
		b.WriteString("PQPeer = " + peer.PQPeer + "\n")
		if peer.PresharedKey != "" {
			b.WriteString("PresharedKey = " + peer.PresharedKey + "\n")
		}
		if i < len(endpoints) && len(endpoints[i]) > 0 {
			b.WriteString("Endpoint = " + strings.Join(endpoints[i], ", ") + "\n")
		}
		if len(peer.AllowedIPs) > 0 {
			b.WriteString("AllowedIPs = " + strings.Join(peer.AllowedIPs, ", ") + "\n")
		}
		if peer.PersistentKeepaliveInterval > 0 {
			b.WriteString("PersistentKeepalive = " + strconv.Itoa(peer.PersistentKeepaliveInterval) + "\n")
		}
	}
	return b.String()
}

// PathStat 是 AXIS 一条路径的状态（WireGuard 没有）。
type PathStat struct {
	Endpoint string `json:"endpoint"`
	State    string `json:"state"` // new / up / down
	RTTMicro uint64 `json:"rtt_usec,omitempty"`
}

// parseUAPIStats 解析 UAPI get=1 的输出（wireguard-go 的 IpcGet 与 axis-tun 的套接字同一格式）。
// 多个 peer 时字节数累加、握手取最近一次。
func parseUAPIStats(ipc string) RuntimeStats {
	var st RuntimeStats
	for _, line := range strings.Split(ipc, "\n") {
		key, value, ok := strings.Cut(strings.TrimSpace(line), "=")
		if !ok {
			continue
		}
		switch key {
		case "last_handshake_time_sec":
			if v, err := strconv.ParseInt(value, 10, 64); err == nil && v > st.LastHandshakeUnix {
				st.LastHandshakeUnix = v
			}
		case "tx_bytes":
			if v, err := strconv.ParseUint(value, 10, 64); err == nil {
				st.PeerTxBytes += v
			}
		case "rx_bytes":
			if v, err := strconv.ParseUint(value, 10, 64); err == nil {
				st.PeerRxBytes += v
			}
		case "protocol_version":
			st.ProtocolVersion, _ = strconv.Atoi(value)
		case "path_endpoint":
			st.Paths = append(st.Paths, PathStat{Endpoint: value})
		case "path_state":
			if n := len(st.Paths); n > 0 {
				st.Paths[n-1].State = value
			}
		case "path_rtt_usec":
			if n := len(st.Paths); n > 0 {
				st.Paths[n-1].RTTMicro, _ = strconv.ParseUint(value, 10, 64)
			}
		}
	}
	return st
}

// uapiHandshakeDone：任一 peer 的 last_handshake_time_sec 非 0 即算握手完成。
func uapiHandshakeDone(ipc string) bool {
	return parseUAPIStats(ipc).LastHandshakeUnix > 0
}

// foreignAXISTunnels 从 `ps -axww -o pid=,args=` 的输出里找正在承载隧道的 axis-tun（不算 skip 里的进程、
// 也不算 show / genkey / pubkey 这类一次性命令）。同一把密钥被两个 axis-tun 同时使用时，两者会互相顶掉对端的会话。
func foreignAXISTunnels(psOutput string, skip map[int]bool) []string {
	var found []string
	for _, line := range strings.Split(psOutput, "\n") {
		line = strings.TrimSpace(line)
		pidText, args, ok := strings.Cut(line, " ")
		if !ok {
			continue
		}
		pid, err := strconv.Atoi(pidText)
		if err != nil || skip[pid] {
			continue
		}
		args = strings.TrimSpace(args)
		rest, ok := axisTunArgs(args)
		if !ok {
			continue
		}
		if sub, _, _ := strings.Cut(rest, " "); sub == "show" || sub == "genkey" || sub == "pubkey" || sub == "init" || sub == "pair" || sub == "pq-import" || sub == "fingerprint" {
			continue
		}
		found = append(found, fmt.Sprintf("pid %d（%s）", pid, args))
	}
	return found
}

// axisTunArgs 判断命令行的程序是不是 axis-tun（路径里可以有空格），返回它后面的参数。
// 程序名之前出现「 -」说明 axis-tun 只是别的程序的参数。
func axisTunArgs(args string) (string, bool) {
	for from := 0; ; {
		i := strings.Index(args[from:], "axis-tun")
		if i < 0 {
			return "", false
		}
		i += from
		end := i + len("axis-tun")
		startOK := i == 0 || args[i-1] == '/'
		endOK := end == len(args) || args[end] == ' '
		if startOK && endOK && !strings.Contains(args[:i], " -") {
			return strings.TrimSpace(args[end:]), true
		}
		from = end
	}
}

// axis-tun 建好接口、开好 UAPI 套接字后在 stderr 打的就绪行：
//
//	用户态「axis-tun: utun7, 1 peer(s), ...」；内核态「axis-tun: axis0 on the kernel data path (D011), 1 peer(s), ...」
//
// （内核态的 UAPI 套接字从 AXIS v5 起才有）。
var axisReadyLine = regexp.MustCompile(`^axis-tun: ((?:utun|axis)[0-9]+)(?:, | on the kernel data path \(D011\), )[0-9]+ peer`)

func parseAXISReadyLine(line string) (string, bool) {
	m := axisReadyLine.FindStringSubmatch(strings.TrimSpace(line))
	if m == nil {
		return "", false
	}
	return m[1], true
}
