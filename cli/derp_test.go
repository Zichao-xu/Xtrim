package main

import "testing"

func TestRelayAddress(t *testing.T) {
	for raw, want := range map[string]string{"https://example.org": "example.org:443", "https://[::1]:8443/": "[::1]:8443"} {
		if got, err := relayAddress(raw); err != nil || got != want {
			t.Fatalf("%q got %q %v", raw, got, err)
		}
	}
	for _, raw := range []string{"http://host", "https://", "https://user@host", "https://host/path", "https://host?", "https://host#x", "https://host:", "https://host:65536", "https://host:0"} {
		if _, err := relayAddress(raw); err == nil {
			t.Errorf("accepted %q", raw)
		}
	}
}
