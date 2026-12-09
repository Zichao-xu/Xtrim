package config

import "testing"

const testKey = "YAnz6XKiKnU9lEbWOxe2Iq7uTAU7mZTXuLzyiQwMcHc="

func TestValidateRejectsEmptyProfile(t *testing.T) {
	if err := Validate(&Profile{Name: "home"}); err == nil {
		t.Fatal("empty profile must be rejected")
	}
}

func TestValidateContent(t *testing.T) {
	ok := "[Interface]\nPrivateKey = " + testKey + "\nAddress = 10.0.0.2/32\n\n[Peer]\nPublicKey = " + testKey + "\nAllowedIPs = 0.0.0.0/0\n"
	if err := ValidateContent(ok); err != nil {
		t.Fatalf("valid config rejected: %v", err)
	}
	for name, bad := range map[string]string{
		"no peer":     "[Interface]\nPrivateKey = " + testKey + "\nAddress = 10.0.0.2/32\n",
		"bad key":     "[Interface]\nPrivateKey = abc\nAddress = 10.0.0.2/32\n\n[Peer]\nPublicKey = " + testKey + "\n",
		"interface":   "[Interface]\n",
		"no address":  "[Interface]\nPrivateKey = " + testKey + "\n\n[Peer]\nPublicKey = " + testKey + "\n",
		"peer no key": "[Interface]\nPrivateKey = " + testKey + "\nAddress = 10.0.0.2/32\n\n[Peer]\nEndpoint = a:1\n",
	} {
		if err := ValidateContent(bad); err == nil {
			t.Errorf("%s: want error", name)
		}
	}
}
