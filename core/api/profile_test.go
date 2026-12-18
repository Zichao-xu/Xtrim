package api

import (
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"

	"github.com/wgsense/core/internal/config"
	"github.com/wgsense/core/internal/policy"
	"github.com/wgsense/core/internal/tunnel"
)

type recordingTunnel struct {
	serviceTestTunnel
	saved   map[string]string
	deleted []string
}

func (r *recordingTunnel) SaveProfile(name, content string) error {
	r.saved[name] = content
	return nil
}
func (r *recordingTunnel) DeleteProfile(name string) error {
	r.deleted = append(r.deleted, name)
	return nil
}

func newProfileTestServer() (*Server, *recordingTunnel) {
	tun := &recordingTunnel{saved: map[string]string{}}
	tun.state.Store(tunnel.StateDisconnected)
	eng := policy.New(config.Default(), serviceTestLocation{}, tun, serviceTestHealth{}, &serviceTestPause{})
	return New("", eng, nil, nil), tun
}

const key = "YAnz6XKiKnU9lEbWOxe2Iq7uTAU7mZTXuLzyiQwMcHc="
const goodConf = "[Interface]\nPrivateKey = " + key + "\nAddress = 10.0.0.2/32\n\n[Peer]\nPublicKey = " + key + "\nAllowedIPs = 0.0.0.0/0\n"

func post(h http.HandlerFunc, url, body string) *httptest.ResponseRecorder {
	rec := httptest.NewRecorder()
	h(rec, httptest.NewRequest(http.MethodPost, url, strings.NewReader(body)))
	return rec
}

// #10：不认识的格式不能把已有配置覆盖成只有 [Interface] 的空壳。
func TestProfileSaveRejectsIncompleteProfile(t *testing.T) {
	s, tun := newProfileTestServer()
	for _, body := range []string{
		`{"Name":"home"}`,
		`{"name":"home","something":"else"}`,
		`{"Name":"home","Interface":{"PrivateKey":"` + key + `","Address":"10.0.0.2/32"}}`,
	} {
		if rec := post(s.handleProfileSave, "/api/profile/save", body); rec.Code == http.StatusOK {
			t.Errorf("%s accepted: %s", body, rec.Body)
		}
	}
	if len(tun.saved) != 0 {
		t.Fatalf("incomplete profile written: %v", tun.saved)
	}
}

func TestProfileSaveAcceptsBothFormats(t *testing.T) {
	s, tun := newProfileTestServer()
	if rec := post(s.handleProfileSave, "/api/profile/save", `{"name":"home","content":`+jsonString(goodConf)+`}`); rec.Code != http.StatusOK {
		t.Fatalf("content form: %d %s", rec.Code, rec.Body)
	}
	if tun.saved["home"] != goodConf {
		t.Fatalf("saved = %q", tun.saved["home"])
	}
	fields := `{"Name":"work","Interface":{"PrivateKey":"` + key + `","Address":"10.0.0.3/32"},"Peers":[{"PublicKey":"` + key + `","AllowedIPs":["0.0.0.0/0"]}]}`
	if rec := post(s.handleProfileSave, "/api/profile/save", fields); rec.Code != http.StatusOK {
		t.Fatalf("field form: %d %s", rec.Code, rec.Body)
	}
	if !strings.Contains(tun.saved["work"], key) {
		t.Fatalf("saved = %q", tun.saved["work"])
	}
}

func TestProfileImportRejectsIncompleteContent(t *testing.T) {
	s, tun := newProfileTestServer()
	if rec := post(s.handleProfileImport, "/api/profile/import", `{"name":"home","content":"[Interface]\n"}`); rec.Code == http.StatusOK {
		t.Fatal("empty interface accepted")
	}
	if len(tun.saved) != 0 {
		t.Fatal("written")
	}
}

func TestProfileDeleteAcceptsQueryOrBody(t *testing.T) {
	s, tun := newProfileTestServer()
	if rec := post(s.handleProfileDelete, "/api/profile/delete?name=a", ""); rec.Code != http.StatusOK {
		t.Fatalf("query: %d %s", rec.Code, rec.Body)
	}
	if rec := post(s.handleProfileDelete, "/api/profile/delete", `{"name":"b"}`); rec.Code != http.StatusOK {
		t.Fatalf("body: %d %s", rec.Code, rec.Body)
	}
	if strings.Join(tun.deleted, ",") != "a,b" {
		t.Fatalf("deleted = %v", tun.deleted)
	}
}

func jsonString(s string) string {
	r := strings.NewReplacer(`\`, `\\`, `"`, `\"`, "\n", `\n`)
	return `"` + r.Replace(s) + `"`
}

func TestAXISPairedProfileImport(t *testing.T) {
	s, tun := newProfileTestServer()
	save := func(conf string) int {
		return post(s.handleProfileImport, "/api/profile/import", `{"name":"axis/default","content":`+jsonString(conf)+`}`).Code
	}
	paired := "[Interface]\nPQIdentity = " + strings.Repeat("a", 15040) + "\nAddress = 192.0.2.1/32\n"
	peer := "[Peer]\nPublicKey = " + key + "\nPQPeer = " + strings.Repeat("b", 19560) + "\nAllowedIPs = 192.0.2.2/32\n"
	full := paired + strings.Repeat(peer, 16)
	if save(full) != 200 {
		t.Fatal("full profile rejected")
	}
	for _, bad := range []string{goodConf, full + peer, paired + peer + "[Peer]\nPublicKey = " + key + "\n", paired + peer + "PQPeer = 00\n", strings.Replace(full, "PQIdentity = a", "PQIdentity = x", 1)} {
		if save(bad) == 200 || tun.saved["axis/default"] != full {
			t.Fatal("invalid profile replaced active profile")
		}
	}
}
