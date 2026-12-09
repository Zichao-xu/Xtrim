package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

// ---------- 网络服务接口 ----------

func apiBase() string {
	if v := os.Getenv("XTRIM_API"); v != "" {
		return strings.TrimRight(v, "/")
	}
	return "http://127.0.0.1:8765"
}

var apiClient = &http.Client{Timeout: 5 * time.Minute}

func apiGet(path string) ([]byte, error) { return apiDo(http.MethodGet, path, nil) }

func apiPost(path string, body any) ([]byte, error) { return apiDo(http.MethodPost, path, body) }

func apiDo(method, path string, body any) ([]byte, error) {
	var reader io.Reader
	if body != nil {
		data, err := json.Marshal(body)
		if err != nil {
			return nil, err
		}
		reader = bytes.NewReader(data)
	}
	req, err := http.NewRequest(method, apiBase()+path, reader)
	if err != nil {
		return nil, err
	}
	if body != nil {
		req.Header.Set("Content-Type", "application/json")
	}
	resp, err := apiClient.Do(req)
	if err != nil {
		return nil, fmt.Errorf("连不上 Xtrim 网络服务（%s）：先打开一次 Xtrim App 启动后台服务", apiBase())
	}
	defer resp.Body.Close()
	data, _ := io.ReadAll(resp.Body)
	if resp.StatusCode >= 300 {
		var e struct {
			Error string `json:"error"`
		}
		if json.Unmarshal(data, &e) == nil && e.Error != "" {
			return nil, errors.New(e.Error)
		}
		return nil, fmt.Errorf("%s %s: HTTP %d %s", method, path, resp.StatusCode, strings.TrimSpace(string(data)))
	}
	return data, nil
}

func urlQueryEscape(s string) string { return url.QueryEscape(s) }

// ---------- 路由器 ----------

func cmdRouter(args []string) error {
	if len(args) == 0 {
		args = []string{"show"}
	}
	switch args[0] {
	case "show":
		r, err := loadRouter()
		if err != nil {
			return err
		}
		if r == nil {
			return errNoRouter
		}
		fmt.Println(r.describe())
		if getSecret(r.ID) != "" {
			fmt.Println("控制器密钥  已保存")
		}
		return nil
	case "set":
		return routerSet(args[1:])
	case "probe":
		r, err := loadRouter()
		if err != nil {
			return err
		}
		if r == nil {
			return errNoRouter
		}
		p, err := probe(sshTarget{host: r.sshHost(), port: r.SSHPort, user: r.SSHUser, key: r.SSHKeyPath})
		if err != nil {
			return err
		}
		fmt.Printf("SSH 可用 · %s · %s\n", pluginTitle(p["plugin"]), p["config"])
		if p["controller"] != "" {
			fmt.Println("控制器    ", p["controller"])
		}
		return nil
	case "setup-key":
		r, err := loadRouter()
		if err != nil {
			return err
		}
		if r == nil {
			return errNoRouter
		}
		password := os.Getenv("XTRIM_ROUTER_PASSWORD")
		if password == "" {
			if password, err = readSecretLine(fmt.Sprintf("%s@%s 的密码: ", r.SSHUser, r.sshHost())); err != nil {
				return err
			}
		}
		key, err := installKey(sshTarget{host: r.sshHost(), port: r.SSHPort, user: r.SSHUser, key: r.SSHKeyPath}, password)
		if err != nil {
			return err
		}
		r.SSHKeyPath = key
		if err := saveRouter(r, nil); err != nil {
			return err
		}
		fmt.Printf("已装上钥匙 %s，以后免密登录\n", key)
		return nil
	}
	return fmt.Errorf("未知的 router 子命令 %q", args[0])
}

func routerSet(args []string) error {
	fs := flag.NewFlagSet("router set", flag.ContinueOnError)
	host := fs.String("host", "", "路由器地址（SSH 主机）")
	user := fs.String("user", "", "SSH 用户，默认 root")
	port := fs.Int("port", 0, "SSH 端口，默认 22")
	key := fs.String("key", "", "SSH 私钥文件；给 default 改回默认钥匙")
	controller := fs.String("controller", "", "控制器地址，如 http://192.168.1.1:9090；不给就从路由器配置里读")
	secretStdin := fs.Bool("secret-stdin", false, "从标准输入读控制器密钥")
	label := fs.String("label", "", "显示名")
	if err := fs.Parse(args); err != nil {
		return err
	}
	r, err := loadRouter()
	if err != nil {
		return err
	}
	if r == nil {
		if *host == "" {
			return errors.New("第一次设置要给 --host")
		}
		r = &backend{ID: newUUID(), Label: "路由器", Scheme: "http", Port: 9090, SSHPort: 22, SSHUser: "root", RulePlugin: "auto"}
	}
	if *host != "" {
		r.SSHHost = *host
		if r.Host == "" {
			r.Host = *host
		}
	}
	if *user != "" {
		r.SSHUser = *user
	}
	if *port != 0 {
		r.SSHPort = *port
	}
	if *key == "default" {
		r.SSHKeyPath = ""
	} else if *key != "" {
		r.SSHKeyPath = *key
	}
	if *label != "" {
		r.Label = *label
	}
	var secret *string
	if v := os.Getenv("XTRIM_SECRET"); v != "" {
		secret = &v
	}
	if *secretStdin {
		v, err := readSecretLine("控制器密钥: ")
		if err != nil {
			return err
		}
		secret = &v
	}
	if *controller != "" {
		if err := applyController(r, *controller); err != nil {
			return err
		}
	} else {
		// 自动：SSH 进路由器，从内核实际用的配置里读控制器端口与密钥
		p, err := probe(sshTarget{host: r.sshHost(), port: r.SSHPort, user: r.SSHUser, key: r.SSHKeyPath})
		if err != nil {
			return fmt.Errorf("%w\n（也可以用 --controller 手动给控制器地址）", err)
		}
		if c := p["controller"]; c != "" {
			portText := c[strings.LastIndex(c, ":")+1:]
			if _, err := strconv.Atoi(portText); err == nil {
				_ = applyController(r, "http://"+bracket(r.sshHost())+":"+portText)
			}
		}
		if secret == nil && p["secret"] != "" {
			s := p["secret"]
			secret = &s
		}
		if p["plugin"] == "openclash" || p["plugin"] == "nikki" {
			r.RulePlugin = p["plugin"]
		}
		if r.Label == "" || r.Label == "路由器" {
			r.Label = pluginTitle(p["plugin"])
		}
		fmt.Printf("找到 %s · %s\n", pluginTitle(p["plugin"]), p["config"])
	}
	if r.SSHHost == r.Host {
		r.SSHHost = ""
	}
	if err := saveRouter(r, secret); err != nil {
		return err
	}
	// 网络服务里的控制器设置（「面板 → 设置 → 控制器」）一并更新；服务没起来就跳过
	body := map[string]any{"address": r.controllerURL()}
	if secret != nil {
		body["secret"] = *secret
	}
	if _, err := apiDo(http.MethodPatch, "/api/proxy/settings", body); err != nil {
		fmt.Fprintln(os.Stderr, "提示：控制器设置未同步到网络服务：", err)
	}
	fmt.Println("已保存：", r.describe())
	return nil
}

func applyController(r *backend, raw string) error {
	if !strings.Contains(raw, "://") {
		raw = "http://" + raw
	}
	u, err := url.Parse(raw)
	if err != nil || u.Hostname() == "" {
		return fmt.Errorf("控制器地址不对: %s", raw)
	}
	r.Scheme = u.Scheme
	r.Host = u.Hostname()
	r.Port = 9090
	if u.Scheme == "https" {
		r.Port = 443
	}
	if p := u.Port(); p != "" {
		r.Port, _ = strconv.Atoi(p)
	}
	r.SecondaryPath = strings.TrimSuffix(u.Path, "/")
	return nil
}

func pluginTitle(p string) string {
	switch p {
	case "openclash":
		return "OpenClash"
	case "nikki":
		return "Nikki"
	}
	return "mihomo"
}

// ---------- SSH 与 App 自带的路由器脚本 ----------

type sshTarget struct {
	host, user, key string
	port            int
}

func (t sshTarget) args(batch bool) []string {
	args := []string{"-o", "ConnectTimeout=8", "-o", "StrictHostKeyChecking=accept-new"}
	if batch {
		args = append(args, "-o", "BatchMode=yes")
	}
	if t.key != "" {
		args = append(args, "-i", expandHome(t.key), "-o", "IdentitiesOnly=yes")
	}
	port := t.port
	if port == 0 {
		port = 22
	}
	return append(args, "-p", strconv.Itoa(port), t.user+"@"+t.host)
}

func expandHome(p string) string {
	if strings.HasPrefix(p, "~/") {
		home, _ := os.UserHomeDir()
		return filepath.Join(home, p[2:])
	}
	return p
}

// routerScript 找 App 自带的 router-sync.sh：xtrim 在 Xtrim.app/Contents/Resources/bin/ 里，脚本在 ../packaging/。
func routerScript() (string, error) {
	candidates := []string{}
	if exe, err := os.Executable(); err == nil {
		if real, err := filepath.EvalSymlinks(exe); err == nil {
			candidates = append(candidates, filepath.Join(filepath.Dir(real), "..", "packaging", "router-sync.sh"))
		}
	}
	candidates = append(candidates, "/Applications/Xtrim.app/Contents/Resources/packaging/router-sync.sh")
	for _, c := range candidates {
		if data, err := os.ReadFile(c); err == nil {
			return string(data), nil
		}
	}
	return "", errors.New("找不到 router-sync.sh：请用 Xtrim.app 里自带的 xtrim（Xtrim.app/Contents/Resources/bin/xtrim）")
}

type sshError struct {
	msg  string
	code int
	auth bool
}

func (e *sshError) Error() string { return e.msg }

func runScript(t sshTarget, args []string, batch bool, extraEnv []string, extraOpts []string) ([]byte, error) {
	script, err := routerScript()
	if err != nil {
		return nil, err
	}
	quoted := []string{"sh", "-s", "--"}
	for _, a := range args {
		quoted = append(quoted, "'"+strings.ReplaceAll(a, "'", `'\''`)+"'")
	}
	cmdArgs := append(append(extraOpts, t.args(batch)...), strings.Join(quoted, " "))
	cmd := exec.Command("/usr/bin/ssh", cmdArgs...)
	cmd.Stdin = strings.NewReader(script)
	cmd.Env = append(os.Environ(), extraEnv...)
	var stdout, stderr bytes.Buffer
	cmd.Stdout = &stdout
	cmd.Stderr = &stderr
	err = cmd.Run()
	if err == nil {
		return stdout.Bytes(), nil
	}
	code := -1
	if ee, ok := err.(*exec.ExitError); ok {
		code = ee.ExitCode()
	}
	text := strings.TrimSpace(stderr.String())
	lower := strings.ToLower(text)
	switch {
	case strings.Contains(lower, "permission denied") || strings.Contains(lower, "too many authentication failures"):
		return nil, &sshError{code: code, auth: true,
			msg: fmt.Sprintf("SSH 免密登录未配置：路由器 %s@%s 不接受本机的钥匙。运行 xtrim router setup-key，输入一次路由器密码即可", t.user, t.host)}
	case code == 3 && text == "":
		return nil, &sshError{code: code, msg: "路由器上没有找到 mihomo：既没有运行中的内核，也没有 /etc/mihomo、/etc/nikki、/etc/openclash 下的配置"}
	case text == "":
		text = fmt.Sprintf("SSH 退出码 %d", code)
	}
	return nil, &sshError{code: code, msg: text}
}

func probe(t sshTarget) (map[string]string, error) {
	out, err := runScript(t, []string{"probe"}, true, nil, nil)
	if err != nil {
		return nil, err
	}
	values := map[string]string{}
	for _, line := range strings.Split(string(out), "\n") {
		if k, v, ok := strings.Cut(line, "="); ok {
			values[k] = v
		}
	}
	if values["dir"] == "" {
		return nil, errors.New("路由器上没有找到 mihomo 的配置目录")
	}
	return values, nil
}

// installKey 与 App 的「设置免密登录」相同：选钥匙（没有就生成 Xtrim 专用的），用一次密码装上，再用钥匙验证。
func installKey(t sshTarget, password string) (string, error) {
	key := ""
	for _, c := range []string{t.key, "~/.ssh/id_ed25519", "~/.ssh/id_rsa", "~/.ssh/xtrim_router_ed25519"} {
		if c == "" {
			continue
		}
		if _, err := os.Stat(expandHome(c) + ".pub"); err == nil {
			key = c
			break
		}
	}
	if key == "" {
		key = "~/.ssh/xtrim_router_ed25519"
		path := expandHome(key)
		_ = os.MkdirAll(filepath.Dir(path), 0o700)
		if err := exec.Command("/usr/bin/ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", "xtrim", "-f", path).Run(); err != nil {
			return "", fmt.Errorf("生成 SSH 钥匙失败: %w", err)
		}
	}
	pub, err := os.ReadFile(expandHome(key) + ".pub")
	if err != nil {
		return "", err
	}
	askpass, err := os.CreateTemp("", "xtrim-askpass-*.sh")
	if err != nil {
		return "", err
	}
	defer os.Remove(askpass.Name())
	_, _ = askpass.WriteString("#!/bin/sh\nprintf '%s\\n' \"$XTRIM_SSH_PASSWORD\"\n")
	askpass.Close()
	_ = os.Chmod(askpass.Name(), 0o700)
	pwTarget := t
	pwTarget.key = ""
	_, err = runScript(pwTarget, []string{"authorize", strings.TrimSpace(string(pub))}, false,
		[]string{"SSH_ASKPASS=" + askpass.Name(), "SSH_ASKPASS_REQUIRE=force", "DISPLAY=:0", "XTRIM_SSH_PASSWORD=" + password},
		[]string{"-o", "PubkeyAuthentication=no", "-o", "PreferredAuthentications=password,keyboard-interactive", "-o", "NumberOfPasswordPrompts=1"})
	if err != nil {
		var se *sshError
		if errors.As(err, &se) && se.auth {
			return "", fmt.Errorf("路由器密码不对，或路由器不允许 %s 用密码登录", t.user)
		}
		return "", err
	}
	t.key = key
	if _, err := probe(t); err != nil {
		var se *sshError
		if errors.As(err, &se) && se.auth {
			return "", errors.New("钥匙已装上，但用钥匙登录仍被拒绝；检查路由器的 SSH 设置")
		}
	}
	return key, nil
}

// ---------- mihomo ----------

func cmdMihomo(args []string) error {
	if len(args) == 0 || args[0] != "sync" {
		return errors.New("用法: xtrim mihomo sync [--geo]")
	}
	fs := flag.NewFlagSet("mihomo sync", flag.ContinueOnError)
	geo := fs.Bool("geo", false, "同时同步 GEO 数据库（约 13 MB，首次同步会自动带上）")
	if err := fs.Parse(args[1:]); err != nil {
		return err
	}
	if err := syncMihomo(*geo); err != nil {
		return err
	}
	fmt.Println("已从路由器同步 mihomo 配置")
	return nil
}

func syncMihomo(forceGeo bool) error {
	r, err := loadRouter()
	if err != nil {
		return err
	}
	if r == nil {
		return errNoRouter
	}
	geo := forceGeo
	if !geo {
		// 本机内核还没有 GEO 库就带上（与 App 相同）
		if raw, err := apiGet("/api/mihomo"); err == nil {
			var st struct {
				GeoReady bool `json:"geo_ready"`
			}
			if json.Unmarshal(raw, &st) == nil && !st.GeoReady {
				geo = true
			}
		}
	}
	t := sshTarget{host: r.sshHost(), port: r.SSHPort, user: r.SSHUser, key: r.SSHKeyPath}
	p, err := probe(t)
	if err != nil {
		return err
	}
	geoFlag := "0"
	if geo {
		geoFlag = "1"
	}
	data, err := runScript(t, []string{"fetch", p["dir"], p["config"], geoFlag}, true, nil, nil)
	if err != nil {
		return fmt.Errorf("从 %s 拉取配置失败: %w", r.sshHost(), err)
	}
	if len(data) <= 64 {
		return fmt.Errorf("路由器上没有 %s", p["config"])
	}
	cache, err := os.UserCacheDir()
	if err != nil {
		return err
	}
	dir := filepath.Join(cache, "WgSense")
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	bundle := filepath.Join(dir, "router-mihomo-cli.tgz")
	if err := os.WriteFile(bundle, data, 0o644); err != nil {
		return err
	}
	defer os.Remove(bundle)
	_, err = apiPost("/api/mihomo/import", map[string]any{
		"bundle":     bundle,
		"origin":     fmt.Sprintf("%s@%s:%s", r.SSHUser, r.sshHost(), p["dir"]),
		"selections": selections(r),
	})
	return err
}

// selections 读路由器上各手选组当前选中的节点（不在 yaml 里，只在内核运行时）。
func selections(r *backend) map[string]string {
	req, err := http.NewRequest(http.MethodGet, strings.TrimRight(r.controllerURL(), "/")+"/proxies", nil)
	if err != nil {
		return nil
	}
	if s := getSecret(r.ID); s != "" {
		req.Header.Set("Authorization", "Bearer "+s)
	}
	resp, err := (&http.Client{Timeout: 8 * time.Second}).Do(req)
	if err != nil {
		return nil
	}
	defer resp.Body.Close()
	var body struct {
		Proxies map[string]struct {
			Type string `json:"type"`
			Now  string `json:"now"`
		} `json:"proxies"`
	}
	if resp.StatusCode != 200 || json.NewDecoder(resp.Body).Decode(&body) != nil {
		return nil
	}
	out := map[string]string{}
	for name, p := range body.Proxies {
		if p.Type == "Selector" && p.Now != "" {
			out[name] = p.Now
		}
	}
	return out
}

// readNoEcho 在终端里读一行而不回显（密码）。
func readNoEcho() (string, error) {
	stty := func(arg string) {
		c := exec.Command("/bin/stty", arg)
		c.Stdin = os.Stdin
		_ = c.Run()
	}
	stty("-echo")
	defer stty("echo")
	var line []byte
	buf := make([]byte, 1)
	for {
		n, err := os.Stdin.Read(buf)
		if n == 0 || err != nil || buf[0] == '\n' {
			break
		}
		if buf[0] != '\r' {
			line = append(line, buf[0])
		}
	}
	return string(line), nil
}
