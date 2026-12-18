package tunnel

import (
	"context"
	"encoding/hex"
	"encoding/json"
	"errors"
	"net/netip"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

type MeshMember struct {
	Paths     []PathStat `json:"paths,omitempty"`
	ID        string     `json:"id"`
	IP        string     `json:"ip"`
	Name      string     `json:"name"`
	Self      bool       `json:"self"`
	Exit      bool       `json:"exit"`
	Route     string     `json:"route,omitempty"`
	Handshake int64      `json:"handshake,omitempty"`
	Rx        uint64     `json:"rx,omitempty"`
	Tx        uint64     `json:"tx,omitempty"`
}

type MeshRoster struct {
	Format    int          `json:"format"`
	Network   string       `json:"network"`
	Members   []MeshMember `json:"members"`
	Local     string       `json:"local"`
	Peer      string       `json:"peer"` // v52 reads this field for legacy pairs.
	Version   string       `json:"version"`
	Effective string       `json:"effective,omitempty"`
}

var errMesh = errors.New("无法连接 AXIS 组网，请检查配对和网关")

func identity(s string) bool {
	b, err := hex.DecodeString(s)
	return err == nil && len(b) == 32 && s == hex.EncodeToString(b) && s != strings.Repeat("0", 64)
}

func parseRoster(data []byte) *MeshRoster {
	var r MeshRoster
	if json.Unmarshal(data, &r) != nil || !identity(r.Network) || len(r.Members) < 2 || len(r.Members) > 100 ||
		(r.Format != 5 && (r.Format != 4 || len(r.Members) != 2)) {
		return nil
	}
	seen := map[string]bool{}
	r.Local, r.Peer, r.Effective = "", "", ""
	r.Version = strings.TrimSpace(meshVersion)
	for i := range r.Members {
		n := &r.Members[i]
		ip, err := netip.ParseAddr(n.IP)
		if err != nil || !ip.Is4() || !ip.IsPrivate() || seen[n.IP] || !identity(n.ID) || seen[n.ID] {
			return nil
		}
		seen[n.IP], seen[n.ID] = true, true
		n.Route, n.Handshake, n.Rx, n.Tx, n.Paths = "", 0, 0, 0, nil
		if n.Self {
			if r.Local != "" {
				return nil
			}
			r.Local = n.IP
		} else {
			if r.Format == 4 {
				r.Peer = n.IP
			}
			if n.Exit {
				n.Route = "exit:" + r.Network + ":" + n.ID
				if r.Format == 4 {
					n.Route = "exit"
				}
			}
		}
	}
	if r.Local == "" {
		return nil
	}
	return &r
}

func (r *MeshRoster) selection(mode string) (*MeshMember, bool) {
	if r == nil {
		return nil, false
	}
	if mode == "home" {
		return nil, true
	}
	for i := range r.Members {
		n := &r.Members[i]
		if n.Route != "" && n.Route == mode {
			return n, true
		}
	}
	return nil, false
}

// Keep observations attached to the authenticated public key, never the row index.
func (r *MeshRoster) observe(ipc string) {
	byID := map[string]*MeshMember{}
	for i := range r.Members {
		n := &r.Members[i]
		if !n.Self {
			byID[n.ID] = n
		}
	}
	for _, block := range strings.Split(ipc, "\npublic_key=")[1:] {
		key, body, ok := strings.Cut(block, "\n")
		if n := byID[key]; ok && n != nil {
			stats := parseUAPIStats(body)
			n.Handshake, n.Rx, n.Tx = stats.LastHandshakeUnix, stats.PeerRxBytes, stats.PeerTxBytes
			n.Paths = stats.Paths
		}
	}
}

func meshCmd(ctx context.Context, bin string, args ...string) *exec.Cmd {
	cmd := exec.CommandContext(ctx, bin, args...)
	cmd.Env = []string{"PATH=/usr/bin:/bin:/usr/sbin:/sbin", "LC_ALL=C"}
	return cmd
}

// Ask the same pinned engine that establishes the session to verify membership.
// No credentials, membership files or caller-supplied commands cross the API.
func (m *darwinManager) meshRoster() *MeshRoster {
	if os.Geteuid() != 0 || len(meshEngine) == 0 || m.axisDir == "" {
		return nil
	}
	st, err := os.Lstat("/var/lib/axis-mesh-pq/network")
	if err != nil || !st.Mode().IsRegular() || st.Size() == 0 {
		return nil
	}
	bin, err := installTool(filepath.Join(m.axisDir, "lib", "axis-mesh"), "axis-mesh", meshEngine)
	if err != nil {
		return nil
	}
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	defer cancel()
	out, err := meshCmd(ctx, bin, "peers", "--json").Output()
	if err != nil {
		return nil
	}
	r := parseRoster(out)
	if r == nil {
		return nil
	}
	if r.Format == 4 {
		st, err := os.Lstat("/var/lib/axis-mesh-pq/gateway")
		if err != nil || !st.Mode().IsRegular() || st.Size() == 0 {
			return nil
		}
	}
	m.infoMu.Lock()
	active, mode := m.meshActive, m.meshEffective
	m.infoMu.Unlock()
	if active != nil {
		if ipc, err := active.uapiGet(); err == nil {
			r.observe(ipc)
			r.Effective = mode
		}
	}
	return r
}

func (m *darwinManager) SetAXISRoute(mode string) error {
	switch mode {
	case "profile":
		if _, _, _, err := m.loadAXISProfile(AXISService); err != nil {
			return err
		}
	default:
		if _, ok := m.meshRoster().selection(mode); !ok {
			return errMesh
		}
	}
	return m.saveAXISSettings(func(s *AXISSettings) { s.Route = mode })
}

func (m *darwinManager) connectMesh(i AXISInfo) error {
	target, ok := i.Mesh.selection(i.Route)
	if !ok {
		return errMesh
	}
	if err := ensureNoActiveSystemVPN(); err != nil {
		return err
	}
	if m.dev != nil || m.axis != nil || len(m.addedRoutes) > 0 || m.dnsSnapshot != nil || m.ipv6 != nil {
		m.cleanup()
	}
	if err := m.ensureNoForeignAXIS(); err != nil {
		return err
	}
	bin, err := installTool(m.axisDir, "axis", meshCLI)
	if err != nil {
		return err
	}
	args := []string{"connect"}
	if i.Mesh.Format == 5 {
		args = []string{"mesh", "connect"}
		if target != nil {
			args = append(args, "--exit-node", target.ID)
		}
	} else if target != nil {
		args = append(args, "--exit-v4")
	}
	m.physIface, _ = getDefaultInterface()
	m.origGateway, _ = getDefaultGateway()
	m.cleaned = false
	m.hasIPv6 = false
	proc, err := launchAXIS(meshCmd(context.Background(), bin, args...), true, AXISUAPIDir, axisStartTimeout, m.logf)
	if err != nil {
		m.logf("AXIS Mesh: %v", err)
		return errMesh
	}
	m.axis, m.axisKernel, m.tunName = proc, false, proc.iface
	if err := os.WriteFile(m.axisPidPath(), []byte(strconv.Itoa(proc.pid())+"\n"), 0600); err != nil {
		m.cleanup()
		return err
	}
	ipc, err := proc.uapiGet()
	i.Mesh.observe(ipc)
	if err != nil || (target != nil && target.Handshake == 0) || (i.Mesh.Format == 4 && !uapiHandshakeDone(ipc)) || parseUAPIStats(ipc).ProtocolVersion != 247 {
		m.cleanup()
		return errMesh
	}
	var endpoints []string
	for _, line := range strings.Split(ipc, "\n") {
		if ep, ok := strings.CutPrefix(line, "endpoint="); ok {
			if a, e := netip.ParseAddrPort(ep); e == nil {
				endpoints = append(endpoints, a.Addr().String())
			}
		}
	}
	m.setInfo(func() {
		m.fullTunnel = target != nil
		m.meshActive, m.meshEffective = proc, i.Route
		m.endpointIPs = endpoints
		if target != nil {
			m.dnsServers = []string{target.IP}
		}
	})
	m.notifyState()
	return nil
}
