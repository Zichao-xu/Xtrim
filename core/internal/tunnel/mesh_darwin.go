package tunnel

import (
	"context"
	"errors"
	"net/netip"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

type MeshPair struct {
	Local   string `json:"local"`
	Peer    string `json:"peer"`
	Version string `json:"version"`
}

var errMesh = errors.New("无法连接 AXIS 组网，请检查配对和网关")

func parseMeshPair(text string) *MeshPair {
	pair := &MeshPair{Version: strings.TrimSpace(meshVersion)}
	lines := strings.Split(strings.TrimSpace(text), "\n")
	if len(lines) != 3 || lines[0] != "Signed members (availability not checked)" {
		return nil
	}
	for _, line := range lines[1:] {
		f := strings.Fields(line)
		if len(f) != 2 {
			return nil
		}
		ip, err := netip.ParseAddr(f[0])
		if err != nil || !ip.Is4() || !ip.IsPrivate() {
			return nil
		}
		switch f[1] {
		case "self":
			pair.Local = f[0]
		case "peer":
			pair.Peer = f[0]
		default:
			return nil
		}
	}
	if pair.Peer == "" || pair.Local == "" || pair.Local == pair.Peer {
		return nil
	}
	return pair
}

func meshCmd(ctx context.Context, bin string, args ...string) *exec.Cmd {
	cmd := exec.CommandContext(ctx, bin, args...)
	cmd.Env = []string{"PATH=/usr/bin:/bin:/usr/sbin:/sbin", "LC_ALL=C"}
	return cmd
}

// Ask the same pinned engine that establishes the session to verify membership.
// No credentials, membership files or caller-supplied commands cross the API.
func (m *darwinManager) meshPair() *MeshPair {
	if os.Geteuid() != 0 || len(meshEngine) == 0 || m.axisDir == "" {
		return nil
	}
	for _, name := range []string{"gateway", "network"} {
		st, err := os.Lstat("/var/lib/axis-mesh-pq/" + name)
		if err != nil || !st.Mode().IsRegular() || st.Size() == 0 {
			return nil
		}
	}
	bin, err := installTool(filepath.Join(m.axisDir, "lib", "axis-mesh"), "axis-mesh", meshEngine)
	if err != nil {
		return nil
	}
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	defer cancel()
	out, err := meshCmd(ctx, bin, "peers").Output()
	if err != nil {
		return nil
	}
	return parseMeshPair(string(out))
}

func (m *darwinManager) SetAXISRoute(mode string) error {
	switch mode {
	case "profile":
		if _, _, _, err := m.loadAXISProfile(AXISService); err != nil {
			return err
		}
	case "home", "exit":
		if m.meshPair() == nil {
			return errMesh
		}
	default:
		return errMesh
	}
	return m.saveAXISSettings(func(s *AXISSettings) { s.Route = mode })
}

func (m *darwinManager) connectMesh(i AXISInfo) error {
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
	if i.Route == "exit" {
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
	if err != nil || !uapiHandshakeDone(ipc) || parseUAPIStats(ipc).ProtocolVersion != 247 {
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
	m.setInfo(func() { m.fullTunnel = i.Route == "exit"; m.endpointIPs = endpoints })
	m.notifyState()
	return nil
}
