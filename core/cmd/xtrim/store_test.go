package main

import (
	"encoding/base64"
	"testing"
)

func TestParsePlistTop(t *testing.T) {
	payload := []byte(`[{"id":"A","host":"10.0.0.1","port":9090}]`)
	plist := []byte(`<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>nested</key>
	<dict>
		<key>inner</key>
		<string>skip me</string>
	</dict>
	<key>proxyPanel.backends</key>
	<data>
	` + base64.StdEncoding.EncodeToString(payload) + `
	</data>
	<key>list</key>
	<array><string>x</string></array>
	<key>profiles.activeName</key>
	<string>home</string>
	<key>flag</key>
	<true/>
</dict>
</plist>`)
	got, err := parsePlistTop(plist)
	if err != nil {
		t.Fatal(err)
	}
	if string(got["proxyPanel.backends"]) != string(payload) {
		t.Errorf("backends = %q", got["proxyPanel.backends"])
	}
	if string(got["profiles.activeName"]) != "home" {
		t.Errorf("activeName = %q", got["profiles.activeName"])
	}
	if _, ok := got["inner"]; ok {
		t.Error("nested key leaked to top level")
	}
}

func TestApplyController(t *testing.T) {
	b := &backend{}
	if err := applyController(b, "192.168.1.1:9090"); err != nil {
		t.Fatal(err)
	}
	if b.Scheme != "http" || b.Host != "192.168.1.1" || b.Port != 9090 {
		t.Fatalf("%+v", b)
	}
	if b.controllerURL() != "http://192.168.1.1:9090" {
		t.Fatal(b.controllerURL())
	}
}
