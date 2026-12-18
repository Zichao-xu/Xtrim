package config

import (
	"encoding/base64"
	"encoding/hex"
	"errors"
	"fmt"
	"strings"
)

// ValidateAXISContent 解析 AXIS 配置文本再检查。
func ValidateAXISContent(content string) error {
	p, err := Parse(strings.NewReader(content), "")
	if err != nil {
		return err
	}
	return ValidateAXIS(p)
}

func ValidateAXIS(p *Profile) error {
	if p == nil {
		return errors.New("配置为空")
	}
	// Hex lengths of v8 pq_identity and pin || pq_pair. axis-tun verifies signatures.
	if p.Interface.PrivateKey != "" || !pqHex(p.Interface.PQIdentity, 15040) {
		return errors.New("请导入已配对的 AXIS 配置（需要 PQIdentity 和 PQPeer），旧私钥无法直接使用")
	}
	if len(p.Peers) > 16 {
		return errors.New("AXIS 最多支持 16 个对端")
	}
	if strings.TrimSpace(p.Interface.Address) == "" {
		return errors.New("缺少地址 Address")
	}
	if len(p.Peers) == 0 {
		return errors.New("至少要有一个 [Peer]")
	}
	for i, peer := range p.Peers {
		if !pqHex(peer.PQPeer, 19560) {
			return fmt.Errorf("第 %d 个对端缺少有效的 PQPeer 配对记录", i+1)
		}
		if peer.PresharedKey != "" {
			if err := checkAXISKey("PresharedKey", peer.PresharedKey); err != nil {
				return err
			}
		}
		if err := checkAXISKey(fmt.Sprintf("第 %d 个 Peer 的公钥 PublicKey", i+1), peer.PublicKey); err != nil {
			return err
		}
	}
	return nil
}

func checkKey(what, key string) error {
	key = strings.TrimSpace(key)
	if key == "" {
		return fmt.Errorf("缺少%s", what)
	}
	raw, err := base64.StdEncoding.DecodeString(key)
	if err != nil || len(raw) != 32 {
		return fmt.Errorf("%s格式不对：应为 44 个字符的 base64", what)
	}
	return nil
}

func pqHex(s string, n int) bool {
	if len(s) != n {
		return false
	}
	_, err := hex.DecodeString(s)
	return err == nil
}

func checkAXISKey(what, key string) error {
	key = strings.TrimSpace(key)
	if len(key) == 64 {
		if raw, err := hex.DecodeString(key); err == nil && len(raw) == 32 {
			return nil
		}
		return fmt.Errorf("%s格式不对：应为 64 位十六进制或 44 个字符的 base64", what)
	}
	if err := checkKey(what, key); err != nil {
		return fmt.Errorf("%s格式不对：应为 64 位十六进制或 44 个字符的 base64", what)
	}
	return nil
}
