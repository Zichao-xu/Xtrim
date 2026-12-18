package engineupdate

import (
	"context"
	"crypto"
	"crypto/rand"
	"crypto/rsa"
	"crypto/sha256"
	"encoding/base64"
	"errors"
	"fmt"
	"os"
	"strings"
	"testing"
)

func TestEngineLifecycle(t *testing.T) {
	key, err := rsa.GenerateKey(rand.Reader, 2048)
	if err != nil {
		t.Fatal(err)
	}
	dir := t.TempDir()
	m := open(dir, "v8", &key.PublicKey)
	check := func(v, wire, kif, mode, want string) {
		t.Helper()
		data := []byte(v)
		line := fmt.Sprintf("AXIS-engine-1 %s %s %s %s %x\n", asset, v, wire, kif, sha256.Sum256(data))
		digest := sha256.Sum256([]byte(line))
		sig, err := rsa.SignPKCS1v15(rand.Reader, key, crypto.SHA256, digest[:])
		if err != nil {
			t.Fatal(err)
		}
		if mode == "signature" {
			sig[0] ^= 1
		}
		m.fetch = func(_ context.Context, url string, _ int64) ([]byte, error) {
			if mode == "offline" {
				return nil, errors.New("offline")
			}
			if url == feed {
				return []byte(line + base64.StdEncoding.EncodeToString(sig)), nil
			}
			if !strings.HasSuffix(url, "/"+v+"/"+asset) || (want != "ready" && mode != "hash") {
				t.Fatalf("unexpected download %s", url)
			}
			if mode == "hash" {
				return []byte("corrupt"), nil
			}
			return data, nil
		}
		m.Check(context.Background())
		if s := m.Status(); s.State != want {
			t.Fatalf("got %+v want %s", s, want)
		}
	}
	check("v9", "247", "247", "offline", "offline")
	check("v9", "247", "247", "signature", "invalid")
	check("v9", "247", "247", "hash", "invalid")
	check("v9", "3", "247", "", "incompatible")
	check("v9", "247", "2", "", "incompatible")
	check("v7", "247", "247", "", "stale")
	check("v8", "247", "247", "", "current")
	check("v9", "247", "247", "", "ready")
	start := func(want string) {
		t.Helper()
		var calls []string
		err := m.Start([]byte("v8"), func(v string, data []byte) error {
			if string(data) != v {
				t.Fatalf("wrong engine for %s", v)
			}
			calls = append(calls, v)
			if v == "v10" {
				return errors.New("failed readiness")
			}
			return nil
		})
		if err != nil || strings.Join(calls, ",") != want {
			t.Fatalf("start %v: %v", calls, err)
		}
	}
	m = open(dir, "v8", &key.PublicKey)
	start("v9")
	check("v10", "247", "247", "", "ready")
	start("v10,v9")
	m = open(dir, "v8", &key.PublicKey)
	check("v10", "247", "247", "", "rollback")
	start("v9")
	check("v11", "247", "247", "", "ready")
	if err := os.WriteFile(m.path("pending"), []byte("tampered"), 0600); err != nil {
		t.Fatal(err)
	}
	start("v9")
	if m.Status().State != "invalid" {
		t.Fatal("cache tampering not reported")
	}
}

func TestNumericTags(t *testing.T) {
	if number("v9.11") >= number("v10") || number("v8.2.1") <= number("v8.2") || number("v9.0") != number("v9") {
		t.Fatal("tag order")
	}
	for _, tag := range []string{"v1/..", "v-1", "9", "v9.", "v01", "v1.2.3.4"} {
		if number(tag) != "" {
			t.Fatal(tag)
		}
	}
}
