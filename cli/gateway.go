package main

import (
	"errors"
	"io"
	"net"
	"os"
	"strings"
)

// The SSH exchange supplies endpoint hints only. The signed membership
// and its pair secret authenticate the router on either path.
func gatewayArgs(data string, local []net.Addr) ([]string, error) {
	f := strings.Fields(data)
	if len(f) < 2 || len(f) > 3 {
		return nil, errors.New("missing gateway information, run axis link again")
	}
	ip, subnet, err := net.ParseCIDR(f[0] + "/" + f[1])
	if err != nil || ip.To4() == nil || !ip.IsPrivate() {
		return nil, errors.New("expected a private IPv4 home network")
	}
	for _, a := range local {
		if addr, ok := a.(*net.IPNet); ok && subnet.Contains(addr.IP) && addr.Contains(ip) {
			return []string{"--via", ip.String()}, nil
		}
	}
	if len(f) != 3 || net.ParseIP(f[2]).To4() == nil {
		return nil, errors.New("missing WAN address, specify --via IPv4")
	}
	return []string{"--via", f[2], "--subnet", subnet.String()}, nil
}

func linkedArgs(args []string) ([]string, error) {
	// A direct roster supplies its own endpoints. The engine verifies the
	// complete signature before accepting any route.
	if f, err := os.Open("/var/lib/axis-mesh-pq/network"); err == nil {
		defer f.Close()
		var header [8]byte
		if _, err := io.ReadFull(f, header[:]); err == nil && string(header[:]) == "AXISPQ5\x00" {
			return args, nil
		}
	}
	data, err := os.ReadFile("/var/lib/axis-mesh-pq/gateway")
	if os.IsNotExist(err) {
		return args, nil
	}
	if err != nil {
		return nil, err
	}
	addrs, err := net.InterfaceAddrs()
	if err != nil {
		return nil, err
	}
	opts, err := gatewayArgs(string(data), addrs)
	return append(args, opts...), err
}
