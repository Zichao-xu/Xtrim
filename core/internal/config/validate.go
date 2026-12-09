package config

import (
	"encoding/base64"
	"errors"
	"fmt"
	"strings"
)

// Validate 检查一份配置能不能用来连 WireGuard：私钥、地址、至少一个带公钥的 Peer。
// 保存前先验，缺东西就拒绝，不拿半份配置覆盖已有的。
func Validate(p *Profile) error {
	if p == nil {
		return errors.New("配置为空")
	}
	if err := checkKey("私钥 PrivateKey", p.Interface.PrivateKey); err != nil {
		return err
	}
	if strings.TrimSpace(p.Interface.Address) == "" {
		return errors.New("缺少地址 Address")
	}
	if len(p.Peers) == 0 {
		return errors.New("至少要有一个 [Peer]")
	}
	for i, peer := range p.Peers {
		if err := checkKey(fmt.Sprintf("第 %d 个 Peer 的公钥 PublicKey", i+1), peer.PublicKey); err != nil {
			return err
		}
	}
	return nil
}

// ValidateContent 解析 .conf 文本再检查。
func ValidateContent(content string) error {
	p, err := Parse(strings.NewReader(content), "")
	if err != nil {
		return err
	}
	return Validate(p)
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
