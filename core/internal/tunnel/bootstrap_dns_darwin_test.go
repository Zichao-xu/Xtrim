package tunnel

import (
	"context"
	"net"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"

	"golang.org/x/net/dns/dnsmessage"
)

// 假 DoH 服务器：按查询类型回固定地址。
func fakeDoH(t *testing.T, a, aaaa string) *httptest.Server {
	return httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("Content-Type") != "application/dns-message" {
			t.Errorf("content-type = %q", r.Header.Get("Content-Type"))
		}
		var q dnsmessage.Message
		buf := make([]byte, 512)
		n, _ := r.Body.Read(buf)
		if err := q.Unpack(buf[:n]); err != nil {
			t.Fatal(err)
		}
		reply := dnsmessage.Message{Header: dnsmessage.Header{ID: q.ID, Response: true}, Questions: q.Questions}
		hdr := dnsmessage.ResourceHeader{Name: q.Questions[0].Name, Class: dnsmessage.ClassINET, TTL: 60}
		switch q.Questions[0].Type {
		case dnsmessage.TypeA:
			if a != "" {
				var v [4]byte
				copy(v[:], net.ParseIP(a).To4())
				hdr.Type = dnsmessage.TypeA
				reply.Answers = append(reply.Answers, dnsmessage.Resource{Header: hdr, Body: &dnsmessage.AResource{A: v}})
			}
		case dnsmessage.TypeAAAA:
			if aaaa != "" {
				var v [16]byte
				copy(v[:], net.ParseIP(aaaa).To16())
				hdr.Type = dnsmessage.TypeAAAA
				reply.Answers = append(reply.Answers, dnsmessage.Resource{Header: hdr, Body: &dnsmessage.AAAAResource{AAAA: v}})
			}
		}
		out, _ := reply.Pack()
		w.Header().Set("Content-Type", "application/dns-message")
		_, _ = w.Write(out)
	}))
}

func withDoH(t *testing.T, srv *httptest.Server) {
	oldC, oldD, oldU := dohClient, bootstrapDoH, bootstrapUDP
	dohClient = srv.Client()
	bootstrapDoH = []string{srv.URL + "/dns-query"}
	bootstrapUDP = nil
	t.Cleanup(func() { dohClient, bootstrapDoH, bootstrapUDP = oldC, oldD, oldU })
}

func TestBootstrapDoHReturnsRealAddress(t *testing.T) {
	srv := fakeDoH(t, "203.0.113.7", "2001:db8::7")
	defer srv.Close()
	withDoH(t, srv)
	ips, err := lookupEndpointWithBootstrapDNS(context.Background(), "vpn.example.com")
	if err != nil {
		t.Fatal(err)
	}
	if firstNonFakeIP(ips) != "203.0.113.7" {
		t.Fatalf("ips = %v", ips)
	}
}

// 加密 DNS 也只回 Fake-IP 时不能当成功，错误里要说清楚，不能是 <nil>。
func TestBootstrapAllFakeIsAnError(t *testing.T) {
	srv := fakeDoH(t, "198.18.0.9", "")
	defer srv.Close()
	withDoH(t, srv)
	_, err := lookupEndpointWithBootstrapDNS(context.Background(), "vpn.example.com")
	if err == nil {
		t.Fatal("want error")
	}
	if !strings.Contains(err.Error(), "Fake-IP") || strings.Contains(err.Error(), "<nil>") {
		t.Fatalf("err = %v", err)
	}
}

func TestBootstrapIPLiteral(t *testing.T) {
	ips, err := lookupEndpointWithBootstrapDNS(context.Background(), "203.0.113.1")
	if err != nil || len(ips) != 1 || ips[0] != "203.0.113.1" {
		t.Fatalf("ips=%v err=%v", ips, err)
	}
}
