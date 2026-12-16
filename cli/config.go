package main

import (
	"crypto/ecdh"
	"crypto/rand"
	"encoding/base64"
	"encoding/hex"
	"errors"
	"fmt"
	"net"
	"os"
	"path/filepath"
	"regexp"
	"runtime"
	"strconv"
	"strings"
)

func create(file, data string) error {
	f, e := os.OpenFile(file, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
	if e != nil {
		return e
	}
	_, e = f.WriteString(data)
	cerr := f.Close()
	if e != nil {
		return e
	}
	return cerr
}
func decode(s string) ([]byte, error) {
	b, e := hex.DecodeString(s)
	if e != nil || len(b) != 32 {
		b, e = base64.StdEncoding.DecodeString(s)
	}
	if e != nil || len(b) != 32 {
		return nil, errors.New("expected a 32-byte key in hex or base64")
	}
	return b, nil
}
func config(cmd string, a []string) error {
	bad := errors.New("invalid arguments; run axis help")
	if cmd == "peer" {
		return changePeer(a)
	}
	if cmd == "config" && len(a) == 2 && a[0] == "edit" {
		editor := os.Getenv("EDITOR")
		if editor == "" {
			editor = "vi"
			if runtime.GOOS == "windows" {
				editor = "notepad.exe"
			}
		}
		path, e := filepath.Abs(a[1])
		if e != nil {
			return e
		}
		return run(editor, path)
	}
	if len(a) != 1 {
		return bad
	}
	file := a[0]
	switch cmd {
	case "config":
		b, e := os.ReadFile(file)
		if e != nil {
			return e
		}
		for _, l := range strings.Split(string(b), "\n") {
			s, _, _ := strings.Cut(l, "#")
			s = strings.TrimSpace(s)
			if s == "" {
				continue
			}
			if strings.EqualFold(s, "[Interface]") || strings.EqualFold(s, "[Peer]") {
				fmt.Println(s)
				continue
			}
			k, v, ok := strings.Cut(s, "=")
			if !ok {
				continue
			}
			k = strings.TrimSpace(k)
			switch strings.ToLower(k) {
			case "address", "allowedips", "listenport", "endpoint", "publickey", "datapath", "persistentkeepalive", "lanes", "workers", "duplicate", "table":
				fmt.Printf("%s = %s\n", k, strconv.QuoteToASCII(strings.TrimSpace(v)))
			case "privatekey", "presharedkey":
				fmt.Println(k, "= [hidden]")
			}
		}
		return nil
	case "genpsk":
		b := make([]byte, 32)
		rand.Read(b)
		return create(file, hex.EncodeToString(b)+"\n")
	case "pubkey":
		b, e := os.ReadFile(file)
		if e != nil {
			return e
		}
		raw, e := decode(strings.TrimSpace(string(b)))
		if e != nil {
			return e
		}
		k, e := ecdh.X25519().NewPrivateKey(raw)
		if e != nil {
			return e
		}
		fmt.Printf("%x\n", k.PublicKey().Bytes())
		return nil
	}
	k, e := ecdh.X25519().GenerateKey(rand.Reader)
	if e != nil {
		return e
	}
	data := hex.EncodeToString(k.Bytes()) + "\n"
	if cmd == "init" {
		data = "[Interface]\nPrivateKey = " + data + "# Set Address and add a peer before starting.\n"
	}
	if e = create(file, data); e != nil {
		return e
	}
	fmt.Printf("%x\n", k.PublicKey().Bytes())
	return nil
}

var hostPattern = regexp.MustCompile("^[A-Za-z0-9_.:-]+$")

func changePeer(a []string) error {
	if !(len(a) == 3 && a[0] == "remove" || len(a) >= 4 && len(a) <= 5 && a[0] == "add") {
		return errors.New("see axis help for peer arguments")
	}
	file := a[1]
	raw, e := decode(a[2])
	if e != nil {
		return e
	}
	key := hex.EncodeToString(raw)
	info, e := os.Lstat(file)
	if e != nil {
		return e
	}
	if !info.Mode().IsRegular() {
		return errors.New("expected a regular configuration file")
	}
	b, e := os.ReadFile(file)
	if e != nil {
		return e
	}
	lines := strings.SplitAfter(string(b), "\n")
	start, found, end, count := -1, -1, len(lines), 0
	seen := false
	prefixes := map[string]bool{}
	for i, line := range lines {
		s, _, _ := strings.Cut(line, "#")
		s = strings.TrimSpace(s)
		if s == "" {
			continue
		}
		if strings.EqualFold(s, "[Interface]") && !seen {
			seen = true
			continue
		}
		if !seen {
			return errors.New("expected [Interface] first")
		}
		if strings.EqualFold(s, "[Peer]") {
			if found >= 0 && end == len(lines) {
				end = i
			}
			start = i
			count++
			continue
		}
		k, v, ok := strings.Cut(s, "=")
		if !ok || strings.HasPrefix(s, "[") {
			return errors.New("unexpected configuration line")
		}
		if strings.EqualFold(strings.TrimSpace(k), "AllowedIPs") {
			for _, item := range strings.Fields(strings.ReplaceAll(v, ",", " ")) {
				if _, network, e := net.ParseCIDR(item); e == nil {
					prefixes[network.String()] = true
				}
			}
		}
		if strings.EqualFold(strings.TrimSpace(k), "PublicKey") {
			pub, e := decode(strings.TrimSpace(v))
			if e != nil {
				return e
			}
			if hex.EncodeToString(pub) == key {
				if found >= 0 {
					return errors.New("ambiguous peer")
				}
				found = start
			}
		}
	}
	if !seen {
		return errors.New("missing [Interface]")
	}
	var data string
	if a[0] == "remove" {
		if found < 0 {
			return errors.New("peer not found")
		}
		data = strings.Join(lines[:found], "") + strings.Join(lines[end:], "")
	} else {
		if found >= 0 || count >= 16 {
			return errors.New("peer exists or limit reached")
		}
		_, network, e := net.ParseCIDR(a[3])
		if e == nil && prefixes[network.String()] {
			return errors.New("allowed prefix already belongs to a peer")
		}
		if e != nil {
			return errors.New("invalid allowed CIDR")
		}
		data = string(b) + "\n[Peer]\nPublicKey = " + key + "\nAllowedIPs = " + a[3] + "\n"
		if len(a) == 5 {
			h, p, e := net.SplitHostPort(a[4])
			port, pe := strconv.ParseUint(p, 10, 16)
			if e != nil || !hostPattern.MatchString(h) || pe != nil || port == 0 || len(a[4]) > 255 {
				return errors.New("invalid endpoint")
			}
			data += "Endpoint = " + a[4] + "\n"
		}
	}
	tmp, e := os.CreateTemp(filepath.Dir(file), ".axis-*")
	if e != nil {
		return e
	}
	defer os.Remove(tmp.Name())
	_, e = tmp.WriteString(data)
	cerr := tmp.Close()
	if e != nil {
		return e
	}
	if cerr != nil {
		return cerr
	}
	return os.Rename(tmp.Name(), file)
}
