package config

import "testing"

const testKey = "YAnz6XKiKnU9lEbWOxe2Iq7uTAU7mZTXuLzyiQwMcHc="

func TestValidateRejectsEmptyProfile(t *testing.T) {
	if err := ValidateAXIS(&Profile{Name: "home"}); err == nil {
		t.Fatal("empty profile must be rejected")
	}
}

func TestValidateAXISContent(t *testing.T) {
	ok := "[Interface]\nPrivateKey = " + testKey + "\nAddress = 10.0.0.2/32\n\n[Peer]\nPublicKey = " + testKey + "\nAllowedIPs = 0.0.0.0/0\n"
	if err := ValidateAXISContent(ok); err == nil {
		t.Fatalf("legacy config accepted: %v", err)
	}
	for name, bad := range map[string]string{
		"no peer":     "[Interface]\nPrivateKey = " + testKey + "\nAddress = 10.0.0.2/32\n",
		"bad key":     "[Interface]\nPrivateKey = abc\nAddress = 10.0.0.2/32\n\n[Peer]\nPublicKey = " + testKey + "\n",
		"interface":   "[Interface]\n",
		"no address":  "[Interface]\nPrivateKey = " + testKey + "\n\n[Peer]\nPublicKey = " + testKey + "\n",
		"peer no key": "[Interface]\nPrivateKey = " + testKey + "\nAddress = 10.0.0.2/32\n\n[Peer]\nEndpoint = a:1\n",
	} {
		if err := ValidateAXISContent(bad); err == nil {
			t.Errorf("%s: want error", name)
		}
	}
}
