package tunnel

import (
	"bytes"
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"strings"
	"time"

	"golang.org/x/net/dns/dnsmessage"
)

// 系统 DNS 只给 Fake-IP 时，绕开局域网代理直接问公共 DNS。
//
// 先走 DoH（HTTPS 上的 DNS）：透明代理的路由器通常劫持所有 53 端口查询，明文 UDP 照样拿回 Fake-IP；
// DoH 是普通 HTTPS 连接，劫持不了内容。服务器用 IP 直连，不依赖要解析的 DNS 本身。
// 国内的放前面：出站拦截打开时，物理网卡只放行国内地址。最后才退回明文 UDP。
var bootstrapDoH = []string{
	"https://223.5.5.5/dns-query",  // 阿里
	"https://1.12.12.12/dns-query", // 腾讯 DNSPod
	"https://1.1.1.1/dns-query",    // Cloudflare
	"https://8.8.8.8/dns-query",    // Google
}

var bootstrapUDP = []string{"223.5.5.5:53", "119.29.29.29:53", "1.1.1.1:53", "8.8.8.8:53"}

// lookupEndpointWithBootstrapDNS 返回第一组含真实地址的结果；全部失败时错误里写明每一路的原因。
func lookupEndpointWithBootstrapDNS(ctx context.Context, host string) ([]string, error) {
	if ip := net.ParseIP(host); ip != nil {
		return []string{host}, nil
	}
	var reasons []string
	for _, server := range bootstrapDoH {
		ips, err := lookupDoH(ctx, server, host)
		if err == nil && firstNonFakeIP(ips) != "" {
			return ips, nil
		}
		reasons = append(reasons, fmt.Sprintf("%s: %s", strings.TrimSuffix(strings.TrimPrefix(server, "https://"), "/dns-query"), describeBootstrap(ips, err)))
	}
	for _, server := range bootstrapUDP {
		ips, err := lookupUDP(ctx, server, host)
		if err == nil && firstNonFakeIP(ips) != "" {
			return ips, nil
		}
		reasons = append(reasons, fmt.Sprintf("udp %s: %s", server, describeBootstrap(ips, err)))
	}
	return nil, errors.New(strings.Join(reasons, "；"))
}

func describeBootstrap(ips []string, err error) string {
	switch {
	case err != nil:
		return err.Error()
	case len(ips) == 0:
		return "没有地址"
	default:
		return "仍是 Fake-IP " + strings.Join(ips, ",")
	}
}

// 直连、不走系统代理设置；证书照常校验（这几家的证书都签了 IP）。
var dohClient = &http.Client{
	Timeout: 4 * time.Second,
	Transport: &http.Transport{
		Proxy:               nil,
		DialContext:         (&net.Dialer{Timeout: 3 * time.Second}).DialContext,
		TLSHandshakeTimeout: 3 * time.Second,
		TLSClientConfig:     &tls.Config{MinVersion: tls.VersionTLS12},
		ForceAttemptHTTP2:   true,
	},
}

// lookupDoH 按 RFC 8484 用 POST 发 A 与 AAAA 查询。
func lookupDoH(ctx context.Context, server, host string) ([]string, error) {
	var out []string
	var firstErr error
	for _, qt := range []dnsmessage.Type{dnsmessage.TypeA, dnsmessage.TypeAAAA} {
		ips, err := dohQuery(ctx, server, host, qt)
		if err != nil {
			if firstErr == nil {
				firstErr = err
			}
			continue
		}
		out = append(out, ips...)
	}
	if len(out) == 0 && firstErr != nil {
		return nil, firstErr
	}
	return out, nil
}

func dohQuery(ctx context.Context, server, host string, qt dnsmessage.Type) ([]string, error) {
	name, err := dnsmessage.NewName(strings.TrimSuffix(host, ".") + ".")
	if err != nil {
		return nil, err
	}
	msg := dnsmessage.Message{
		Header:    dnsmessage.Header{RecursionDesired: true},
		Questions: []dnsmessage.Question{{Name: name, Type: qt, Class: dnsmessage.ClassINET}},
	}
	packed, err := msg.Pack()
	if err != nil {
		return nil, err
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, server, bytes.NewReader(packed))
	if err != nil {
		return nil, err
	}
	req.Header.Set("Content-Type", "application/dns-message")
	req.Header.Set("Accept", "application/dns-message")
	resp, err := dohClient.Do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("HTTP %d", resp.StatusCode)
	}
	body, err := io.ReadAll(io.LimitReader(resp.Body, 64<<10))
	if err != nil {
		return nil, err
	}
	return parseDNSAnswer(body)
}

func parseDNSAnswer(body []byte) ([]string, error) {
	var reply dnsmessage.Message
	if err := reply.Unpack(body); err != nil {
		return nil, err
	}
	if reply.RCode != dnsmessage.RCodeSuccess {
		return nil, fmt.Errorf("DNS 返回 %v", reply.RCode)
	}
	var ips []string
	for _, a := range reply.Answers {
		switch r := a.Body.(type) {
		case *dnsmessage.AResource:
			ips = append(ips, net.IP(r.A[:]).String())
		case *dnsmessage.AAAAResource:
			ips = append(ips, net.IP(r.AAAA[:]).String())
		}
	}
	return ips, nil
}

func lookupUDP(ctx context.Context, server, host string) ([]string, error) {
	resolver := &net.Resolver{
		PreferGo: true,
		Dial: func(ctx context.Context, network, address string) (net.Conn, error) {
			d := net.Dialer{Timeout: 3 * time.Second}
			return d.DialContext(ctx, "udp", server)
		},
	}
	ctx, cancel := context.WithTimeout(ctx, 4*time.Second)
	defer cancel()
	return resolver.LookupHost(ctx, host)
}
