package main

// Only the relay's ephemeral routing key lives here. Mesh authenticates
// the route and E047 protects the inner packets, including from the relay.
import (
	"bufio"
	"crypto/tls"
	"errors"
	"fmt"
	"net"
	"net/http"
	"net/url"
	"os"
	"strconv"
	"strings"
	"time"

	"go4.org/mem"
	"tailscale.com/derp"
	"tailscale.com/types/key"
)

func relayAddress(s string) (string, error) {
	u, err := url.Parse(s)
	if err != nil || u.Scheme != "https" || u.Hostname() == "" || u.User != nil ||
		strings.ContainsAny(s, "?#") || strings.HasSuffix(u.Host, ":") || (u.Path != "" && u.Path != "/") {
		return "", errors.New("expected DERP server https://host[:port]")
	}
	port := u.Port()
	if port == "" {
		port = "443"
	}
	if n, e := strconv.ParseUint(port, 10, 16); e != nil || n == 0 {
		return "", errors.New("invalid DERP port")
	}
	return net.JoinHostPort(u.Hostname(), port), nil
}

func relayClient(server string) error {
	addr, err := relayAddress(server)
	if err != nil {
		return err
	}
	pipe := os.NewFile(3, "relay")
	if pipe == nil {
		return errors.New("missing relay socket")
	}
	defer pipe.Close()
	if info, e := pipe.Stat(); e != nil || info.Mode()&os.ModeSocket == 0 {
		return errors.New("invalid relay socket")
	}
	parent := os.Getppid()
	go func() {
		for range time.Tick(time.Second) {
			if parent == 1 || os.Getppid() != parent {
				os.Exit(0)
			}
		}
	}()
	c, err := tls.DialWithDialer(&net.Dialer{Timeout: 10 * time.Second}, "tcp", addr, &tls.Config{MinVersion: tls.VersionTLS12})
	if err != nil {
		return err
	}
	defer c.Close()
	c.SetDeadline(time.Now().Add(10 * time.Second))
	req, err := http.NewRequest("GET", "https://"+addr+"/derp", nil)
	if err != nil {
		return err
	}
	req.Header.Set("Upgrade", "DERP")
	req.Header.Set("Connection", "Upgrade")
	if err = req.Write(c); err != nil {
		return err
	}
	rw := bufio.NewReadWriter(bufio.NewReader(c), bufio.NewWriter(c))
	res, err := http.ReadResponse(rw.Reader, req)
	if err != nil {
		return err
	}
	if res.StatusCode != http.StatusSwitchingProtocols || !strings.EqualFold(res.Header.Get("Upgrade"), "DERP") {
		return fmt.Errorf("DERP upgrade failed (%d)", res.StatusCode)
	}
	private := key.NewNode()
	client, err := derp.NewClient(private, c, rw, func(string, ...any) {})
	if err != nil {
		return err
	}
	c.SetDeadline(time.Time{})
	pub := private.Public().Raw32()
	if _, err = pipe.Write(pub[:]); err != nil {
		return err
	}
	go func() {
		defer c.Close()
		var b [32 + 2049]byte
		for {
			n, e := pipe.Read(b[:])
			if e != nil {
				return
			}
			if n <= 32 || n == len(b) {
				continue
			}
			dst := key.NodePublicFromRaw32(mem.B(b[:32]))
			if client.Send(dst, b[32:n]) != nil {
				return
			}
		}
	}()
	for {
		msg, e := client.Recv()
		if e != nil {
			return e
		}
		switch p := msg.(type) {
		case derp.ReceivedPacket:
			if len(p.Data) == 0 || len(p.Data) > 2048 {
				continue
			}
			src := p.Source.Raw32()
			if _, e = pipe.Write(append(src[:], p.Data...)); e != nil {
				return e
			}
		case derp.PingMessage:
			if e = client.SendPong([8]byte(p)); e != nil {
				return e
			}
		}
	}
}
