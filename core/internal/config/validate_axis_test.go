package config

import (
	"strings"
	"testing"
)

func TestValidateAXISAcceptsHexAndBase64Keys(t *testing.T) {
	// 测试用的假密钥，不是任何真实设备的
	hexKey := "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
	b64Key := "yAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBmk="
	for _, k := range []string{hexKey, b64Key} {
		conf := "[Interface]\nPQIdentity = " + strings.Repeat("a", 15040) + "\nAddress = 10.0.0.2/32\n[Peer]\nPQPeer = " + strings.Repeat("b", 19560) + "\nPublicKey = " + k + "\nEndpoint = a.example:1, b.example:2\nAllowedIPs = 0.0.0.0/0\n"
		if err := ValidateAXISContent(conf); err != nil {
			t.Fatalf("AXIS conf with key %q rejected: %v", k[:8], err)
		}
		if k == hexKey && ValidateContent(conf) == nil {
			t.Fatal("WireGuard validation must still reject hex keys")
		}
	}
	if ValidateAXISContent("[Interface]\nPrivateKey = abc\nAddress = 10.0.0.2/32\n[Peer]\nPQPeer = "+strings.Repeat("b", 19560)+"\nPublicKey = abc\n") == nil {
		t.Fatal("bad AXIS key must be rejected")
	}
}
