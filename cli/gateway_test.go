package main

import (
	"net"
	"strings"
	"testing"
)

func TestGatewayRoutes(t *testing.T) {
	hints := "192.168.2.1 24 192.0.2.7"
	_, local, _ := net.ParseCIDR("192.168.2.3/24")
	for _, c := range []struct {
		hints string
		addrs []net.Addr
		want  string
	}{
		{hints, []net.Addr{local}, "--via 192.168.2.1"},
		{hints, nil, "--via 192.0.2.7 --subnet 192.168.2.0/24"},
		{"192.168.2.1 24", nil, ""},
		{"192.168.2.1 24 --exit-v4", nil, ""},
		{"192.168.2.1 24 192.0.2.7 extra", nil, ""},
	} {
		got, err := gatewayArgs(c.hints, c.addrs)
		if (err != nil) != (c.want == "") || strings.Join(got, " ") != c.want {
			t.Fatalf("%q got %v %v", c.hints, got, err)
		}
	}
}
