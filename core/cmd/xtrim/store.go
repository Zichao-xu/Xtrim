package main

import (
	"bytes"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"encoding/xml"
	"errors"
	"fmt"
	"io"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"strings"

	"crypto/rand"
)

// 与 App 共用的存储：App 的偏好设置（UserDefaults，域 com.wgsense.macos）+ 密钥文件。
// 读写都经 macOS 自带的 defaults 命令，保证与正在运行的 App 看到同一份。
const (
	defaultsDomain       = "com.wgsense.macos"
	keyBackends          = "proxyPanel.backends"
	keyActiveBackend     = "proxyPanel.activeBackend"
	keyRemoteBackend     = "proxyPanel.lastRemoteBackend"
	keyActiveProfile     = "profiles.activeName"
	notifyRouterChanged  = "com.wgsense.router-changed"
	notifyProfileChanged = "com.wgsense.profile-changed"
	localBackendID       = "00000000-0000-4000-8000-00000000E415"
)

// backend 与 App 的 MihomoBackend 字段一致（JSON 键名相同），未知字段原样保留。
type backend struct {
	ID            string `json:"id"`
	Label         string `json:"label"`
	Scheme        string `json:"scheme"`
	Host          string `json:"host"`
	Port          int    `json:"port"`
	SecondaryPath string `json:"secondaryPath"`
	SSHHost       string `json:"sshHost"`
	SSHPort       int    `json:"sshPort"`
	SSHUser       string `json:"sshUser"`
	SSHKeyPath    string `json:"sshKeyPath"`
	RulePlugin    string `json:"rulePlugin"`
}

func (b *backend) sshHost() string {
	if b.SSHHost != "" {
		return b.SSHHost
	}
	return b.Host
}

func (b *backend) controllerURL() string {
	u := url.URL{Scheme: b.Scheme, Host: fmt.Sprintf("%s:%d", bracket(b.Host), b.Port), Path: b.SecondaryPath}
	return u.String()
}

func (b *backend) describe() string {
	key := b.SSHKeyPath
	if key == "" {
		key = "默认钥匙"
	}
	return fmt.Sprintf("%s · SSH %s@%s:%d（%s）· 控制器 %s", b.Label, b.SSHUser, b.sshHost(), b.SSHPort, key, b.controllerURL())
}

func bracket(host string) string {
	if strings.Contains(host, ":") {
		return "[" + host + "]"
	}
	return host
}

// readDefaults 读出整个偏好域（XML plist），只解析顶层 key → string / data。
func readDefaults() (map[string][]byte, error) {
	out, err := exec.Command("/usr/bin/defaults", "export", defaultsDomain, "-").Output()
	if err != nil {
		return map[string][]byte{}, nil // 还没有偏好设置（App 没开过）
	}
	return parsePlistTop(out)
}

func parsePlistTop(data []byte) (map[string][]byte, error) {
	dec := xml.NewDecoder(bytes.NewReader(data))
	dec.Strict = false
	values := map[string][]byte{}
	depth := 0
	var key string
	for {
		tok, err := dec.Token()
		if err == io.EOF {
			return values, nil
		}
		if err != nil {
			return nil, err
		}
		switch t := tok.(type) {
		case xml.StartElement:
			depth++
			// plist > dict（depth 2）> key / 值（depth 3）
			if depth != 3 {
				continue
			}
			var text string
			if err := dec.DecodeElement(&text, &t); err != nil {
				// 数组、字典等复合值：跳过
				depth--
				key = ""
				continue
			}
			depth--
			switch t.Name.Local {
			case "key":
				key = text
			case "string":
				values[key] = []byte(text)
				key = ""
			case "data":
				raw, err := base64.StdEncoding.DecodeString(strings.Join(strings.Fields(text), ""))
				if err == nil {
					values[key] = raw
				}
				key = ""
			default:
				key = ""
			}
		case xml.EndElement:
			depth--
		}
	}
}

func readDefaultsString(key string) string {
	values, _ := readDefaults()
	return string(values[key])
}

func writeDefaultsString(key, value string) error {
	if value == "" {
		_ = exec.Command("/usr/bin/defaults", "delete", defaultsDomain, key).Run()
		return nil
	}
	return exec.Command("/usr/bin/defaults", "write", defaultsDomain, key, "-string", value).Run()
}

func writeDefaultsData(key string, data []byte) error {
	return exec.Command("/usr/bin/defaults", "write", defaultsDomain, key, "-data", hex.EncodeToString(data)).Run()
}

func notify(name string) {
	_ = exec.Command("/usr/bin/notifyutil", "-p", name).Run()
}

// 后端列表原样读写：未知字段（App 新版本加的）不丢。
func loadBackends() ([]map[string]any, error) {
	values, err := readDefaults()
	if err != nil {
		return nil, err
	}
	raw := values[keyBackends]
	if len(raw) == 0 {
		return nil, nil
	}
	var list []map[string]any
	if err := json.Unmarshal(raw, &list); err != nil {
		return nil, fmt.Errorf("读不懂 App 里存的路由器设置: %w", err)
	}
	return list, nil
}

func toBackend(m map[string]any) *backend {
	raw, _ := json.Marshal(m)
	b := &backend{Scheme: "http", SSHPort: 22, SSHUser: "root", RulePlugin: "auto"}
	_ = json.Unmarshal(raw, b)
	return b
}

// loadRouter 返回路由器后端：最后选中的非本机后端，没有就取第一个非本机后端（与 App 一致）。
func loadRouter() (*backend, error) {
	list, err := loadBackends()
	if err != nil {
		return nil, err
	}
	remembered := strings.ToUpper(readDefaultsString(keyRemoteBackend))
	var first *backend
	for _, m := range list {
		b := toBackend(m)
		if strings.EqualFold(b.ID, localBackendID) {
			continue
		}
		if strings.EqualFold(b.ID, remembered) {
			return b, nil
		}
		if first == nil {
			first = b
		}
	}
	return first, nil
}

// saveRouter 写回（新增或按 id 更新），并通知 App 重读。
func saveRouter(b *backend, secret *string) error {
	list, err := loadBackends()
	if err != nil {
		return err
	}
	raw, _ := json.Marshal(b)
	var fields map[string]any
	_ = json.Unmarshal(raw, &fields)
	replaced := false
	for i, m := range list {
		if id, _ := m["id"].(string); strings.EqualFold(id, b.ID) {
			for k, v := range fields {
				m[k] = v
			}
			list[i] = m
			replaced = true
		}
	}
	if !replaced {
		list = append(list, fields)
	}
	data, err := json.Marshal(list)
	if err != nil {
		return err
	}
	if err := writeDefaultsData(keyBackends, data); err != nil {
		return err
	}
	if err := writeDefaultsString(keyRemoteBackend, b.ID); err != nil {
		return err
	}
	if readDefaultsString(keyActiveBackend) == "" {
		_ = writeDefaultsString(keyActiveBackend, b.ID)
	}
	if secret != nil {
		if err := setSecret(b.ID, *secret); err != nil {
			return err
		}
	}
	notify(notifyRouterChanged)
	return nil
}

func newUUID() string {
	var b [16]byte
	_, _ = rand.Read(b[:])
	b[6] = b[6]&0x0f | 0x40
	b[8] = b[8]&0x3f | 0x80
	return strings.ToUpper(fmt.Sprintf("%x-%x-%x-%x-%x", b[0:4], b[4:6], b[6:8], b[8:10], b[10:]))
}

// 密钥文件：与 App 相同的位置与格式（{"<UUID>": "密钥"}，仅本人可读）。
func secretsPath() string {
	home, _ := os.UserHomeDir()
	return filepath.Join(home, "Library", "Application Support", "WgSense", "mihomo-backend-secrets.json")
}

func loadSecrets() map[string]string {
	out := map[string]string{}
	data, err := os.ReadFile(secretsPath())
	if err == nil {
		_ = json.Unmarshal(data, &out)
	}
	return out
}

func getSecret(id string) string {
	for k, v := range loadSecrets() {
		if strings.EqualFold(k, id) {
			return v
		}
	}
	return ""
}

func setSecret(id, secret string) error {
	all := loadSecrets()
	for k := range all {
		if strings.EqualFold(k, id) {
			delete(all, k)
		}
	}
	if secret != "" {
		all[strings.ToUpper(id)] = secret
	}
	if err := os.MkdirAll(filepath.Dir(secretsPath()), 0o700); err != nil {
		return err
	}
	data, _ := json.Marshal(all)
	tmp := secretsPath() + ".tmp"
	if err := os.WriteFile(tmp, data, 0o600); err != nil {
		return err
	}
	return os.Rename(tmp, secretsPath())
}

var errNoRouter = errors.New("还没有设置路由器：先运行 xtrim router set --host <路由器地址>")
