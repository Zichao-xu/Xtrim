// Package engineupdate maintains AXIS macOS tunnel releases in a private
// service directory. The host supplies the initial engine and starts it.
package engineupdate

import (
	"bytes"
	"context"
	"crypto"
	"crypto/rsa"
	"crypto/sha256"
	"crypto/x509"
	_ "embed"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"encoding/pem"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

//go:embed axis.pem
var publicKey []byte

const feed = "https://zichao-xu.github.io/AXIS/engine-darwin-arm64.txt"
const asset = "axis-tun-darwin-arm64"
const releases = "https://github.com/Zichao-xu/AXIS/releases/download/"

type Status struct {
	Current string `json:"current"`
	Latest  string `json:"latest,omitempty"`
	Pending string `json:"pending,omitempty"`
	State   string `json:"state"`
}
type bundle struct{ Manifest, Data []byte }
type Manager struct {
	mu          sync.Mutex
	dir         string
	baseVersion string
	key         *rsa.PublicKey
	fetch       func(context.Context, string, int64) ([]byte, error)
	status      Status
	busy        bool
	floor       string
}

func New(dir, version string) *Manager {
	block, _ := pem.Decode(publicKey)
	k, err := x509.ParsePKIXPublicKey(block.Bytes)
	if err != nil {
		panic(err)
	}
	return open(dir, version, k.(*rsa.PublicKey))
}

func open(dir, version string, key *rsa.PublicKey) *Manager {
	m := &Manager{dir: dir, baseVersion: version, key: key, fetch: download, status: Status{Current: version, State: "idle"}, floor: number(version)}
	for _, slot := range []string{"current", "pending", "rejected"} {
		v, _, err := m.read(slot)
		if errors.Is(err, os.ErrNotExist) {
			continue
		}
		if err != nil {
			m.status.State = "invalid"
			continue
		}
		if number(v) <= m.floor {
			continue
		}
		m.floor = number(v)
		switch slot {
		case "current":
			m.status.Current = v
		case "pending":
			m.status.Pending = v
			m.status.State = "ready"
		case "rejected":
			m.status.State = "rollback"
		}
	}
	return m
}

// Compare the same one-to-three component numeric tags as the publisher.
// Prefix each component with its length so v10 sorts above v9.
func number(v string) string {
	if !strings.HasPrefix(v, "v") {
		return ""
	}
	parts := strings.Split(v[1:], ".")
	if len(parts) > 3 {
		return ""
	}
	for len(parts) < 3 {
		parts = append(parts, "0")
	}
	var key strings.Builder
	for _, part := range parts {
		if part == "" || len(part) > 1 && part[0] == '0' || strings.Trim(part, "0123456789") != "" {
			return ""
		}
		key.WriteRune(rune(len(part)))
		key.WriteString(part)
	}
	return key.String()
}

func download(ctx context.Context, url string, limit int64) ([]byte, error) {
	req, err := http.NewRequestWithContext(ctx, "GET", url, nil)
	if err != nil {
		return nil, err
	}
	client := http.Client{CheckRedirect: func(r *http.Request, via []*http.Request) error {
		if len(via) > 5 || r.URL.Scheme != "https" {
			return errors.New("invalid redirect")
		}
		return nil
	}}
	res, err := client.Do(req)
	if err != nil {
		return nil, err
	}
	defer res.Body.Close()
	if res.StatusCode != 200 {
		return nil, fmt.Errorf("engine HTTP %d", res.StatusCode)
	}
	b, err := io.ReadAll(io.LimitReader(res.Body, limit+1))
	if int64(len(b)) > limit {
		return nil, errors.New("oversize engine response")
	}
	return b, err
}

var invalid = errors.New("invalid AXIS engine")
var incompatible = errors.New("incompatible engine")

func (m *Manager) verify(raw []byte) (string, string, error) {
	line, encoded, ok := bytes.Cut(raw, []byte("\n"))
	if !ok {
		return "", "", invalid
	}
	sig, e := base64.StdEncoding.DecodeString(string(bytes.TrimSpace(encoded)))
	sum := sha256.Sum256(raw[:len(line)+1])
	if e != nil || rsa.VerifyPKCS1v15(m.key, crypto.SHA256, sum[:], sig) != nil {
		return "", "", invalid
	}
	f := strings.Fields(string(line))
	if len(f) != 6 || f[1] != asset || number(f[2]) == "" || len(f[5]) != 64 {
		return "", "", invalid
	}
	if f[0] != "AXIS-engine-1" || f[3] != "247" || f[4] != "247" {
		return f[2], "", incompatible
	}
	return f[2], f[5], nil
}
func matches(data []byte, hash string) bool {
	digest := sha256.Sum256(data)
	return len(data) > 0 && hex.EncodeToString(digest[:]) == hash
}

func (m *Manager) path(slot string) string { return filepath.Join(m.dir, "engine-"+slot) }
func (m *Manager) read(slot string) (string, []byte, error) {
	b, err := os.ReadFile(m.path(slot))
	if err != nil {
		return "", nil, err
	}
	var pkg bundle
	if json.Unmarshal(b, &pkg) != nil {
		return "", nil, invalid
	}
	v, h, err := m.verify(pkg.Manifest)
	if err != nil || !matches(pkg.Data, h) {
		return "", nil, invalid
	}
	return v, pkg.Data, nil
}
func (m *Manager) Status() Status { m.mu.Lock(); defer m.mu.Unlock(); return m.status }

// Check coalesces timer and manual requests. No network call holds the lock.
func (m *Manager) Check(ctx context.Context) {
	m.mu.Lock()
	if m.busy {
		m.mu.Unlock()
		return
	}
	m.busy = true
	m.status.State = "checking"
	m.status.Latest = ""
	m.mu.Unlock()
	state := "offline"
	defer func() {
		m.mu.Lock()
		defer m.mu.Unlock()
		m.busy = false
		if m.status.State == "checking" || m.status.State == "downloading" {
			m.status.State = state
		}
	}()
	ctx, cancel := context.WithTimeout(ctx, 2*time.Minute)
	defer cancel()
	raw, err := m.fetch(ctx, feed, 4096)
	if err != nil {
		return
	}
	v, h, err := m.verify(raw)
	m.mu.Lock()
	m.status.Latest = v
	floor := m.floor
	current, pending := m.status.Current, m.status.Pending
	m.mu.Unlock()
	if err == incompatible {
		state = "incompatible"
		return
	}
	if err != nil {
		state = "invalid"
		return
	}
	if number(v) <= floor {
		switch {
		case pending != "":
			state = "ready"
		case floor > number(current):
			state = "rollback"
		case number(v) < floor:
			state = "stale"
		default:
			state = "current"
		}
		return
	}
	m.mu.Lock()
	m.status.State = "downloading"
	m.mu.Unlock()
	data, err := m.fetch(ctx, releases+v+"/"+asset, 16<<20)
	if err != nil {
		return
	}
	if !matches(data, h) {
		state = "invalid"
		return
	}
	state = "storage"
	if os.MkdirAll(m.dir, 0700) != nil {
		return
	}
	f, err := os.CreateTemp(m.dir, ".engine-")
	if err != nil {
		return
	}
	defer os.Remove(f.Name())
	err = json.NewEncoder(f).Encode(bundle{raw, data})
	if err == nil {
		err = f.Sync()
	}
	if f.Close() != nil || err != nil {
		return
	}
	m.mu.Lock()
	defer m.mu.Unlock()
	if os.Rename(f.Name(), m.path("pending")) != nil {
		return
	}
	m.floor = number(v)
	m.status.Pending = v
	m.status.State = "ready"
}

// Start tries a staged version only at a connection boundary. The callback
// must stop any failed child before returning. Retain the last working slot.
func (m *Manager) Start(base []byte, launch func(string, []byte) error) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.status.Pending != "" {
		v, data, err := m.read("pending")
		if err == nil && v == m.status.Pending {
			if launch(v, data) == nil {
				m.status.Current = v
				m.status.Pending = ""
				if os.Rename(m.path("pending"), m.path("current")) != nil {
					m.status.State = "storage"
					return nil
				}
				m.status.State = "installed"
				return nil
			}
			m.status.State = "rollback"
			if os.Rename(m.path("pending"), m.path("rejected")) != nil {
				m.status.State = "storage"
			}
		} else {
			m.status.State = "invalid"
		}
		m.status.Pending = ""
	}
	if v, data, err := m.read("current"); err == nil && v == m.status.Current {
		return launch(v, data)
	}
	if m.status.Current != m.baseVersion {
		m.status.State = "invalid"
		m.status.Current = m.baseVersion
	}
	return launch(m.baseVersion, base)
}
