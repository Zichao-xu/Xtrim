// xtrim 是 Xtrim 的命令行工具：查看状态、切换出口、管理 AXIS 配置、设置路由器、同步 mihomo 配置。
//
// 它不另起一套逻辑：网络相关的操作都调用本机网络服务的接口（和 App 用的是同一套），
// 路由器设置与 App 共用同一份存储（App 的偏好设置 + 密钥文件），路由器端脚本也是 App 自带的那份。
// 命令行改了路由器设置会通知正在运行的 App 立即重读。
package main

import (
	"bufio"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"sort"
	"strings"
)

const usage = `用法: xtrim <命令> [参数]

状态与出口
  status [--json]                 当前出口、隧道、网络
  exit [axis|mihomo]              查看或切换出口（AXIS 为实验性）
  connect | disconnect            连接 / 断开 AXIS

AXIS 配置
  profile list                    列出配置（* 为使用中）
  profile import <文件> [--name 名字]
  profile use <名字>              切换使用的配置（隧道连着时自动重连）
  profile export <名字>
  profile delete <名字>

路由器（mihomo）
  router show                     查看路由器设置
  router set --host <地址> [--user root] [--port 22] [--key ~/.ssh/xxx]
             [--controller http://地址:9090] [--secret-stdin]
                                  不给 --controller 时自动从路由器配置里读控制器与密钥
  router setup-key                用路由器密码装上本机钥匙（密码从标准输入读，或环境变量 XTRIM_ROUTER_PASSWORD）
  router probe                    检查 SSH 并找出路由器上的 mihomo
  mihomo sync [--geo]             从路由器同步配置到本机内核（等同 App 的「从路由器同步」）

环境变量
  XTRIM_API      网络服务地址，默认 http://127.0.0.1:8765
  XTRIM_SECRET   控制器密钥（代替 --secret-stdin）
`

func main() {
	if err := run(os.Args[1:]); err != nil {
		fmt.Fprintln(os.Stderr, "xtrim:", err)
		os.Exit(1)
	}
}

func run(args []string) error {
	if len(args) == 0 || args[0] == "-h" || args[0] == "--help" || args[0] == "help" {
		fmt.Print(usage)
		return nil
	}
	cmd, rest := args[0], args[1:]
	switch cmd {
	case "status":
		return cmdStatus(rest)
	case "exit":
		return cmdExit(rest)
	case "connect", "disconnect":
		if _, err := apiPost("/api/"+cmd, nil); err != nil {
			return err
		}
		fmt.Println("ok")
		return nil
	case "profile":
		return cmdProfile(rest)
	case "router":
		return cmdRouter(rest)
	case "mihomo":
		return cmdMihomo(rest)
	default:
		return fmt.Errorf("未知命令 %q（xtrim help 查看用法）", cmd)
	}
}

type statusInfo struct {
	State          string `json:"state"`
	Exit           string `json:"exit"`
	Service        string `json:"service"`
	TrustedNetwork bool   `json:"trusted_network"`
	Paused         bool   `json:"paused"`
	LastHandshake  string `json:"last_handshake"`
	TunnelIF       string `json:"tunnel_interface"`
	Gateway        *struct {
		IP      string `json:"ip"`
		Trusted bool   `json:"trusted"`
	} `json:"gateway"`
}

func cmdStatus(args []string) error {
	fs := flag.NewFlagSet("status", flag.ContinueOnError)
	asJSON := fs.Bool("json", false, "输出原始 JSON")
	if err := fs.Parse(args); err != nil {
		return err
	}
	raw, err := apiGet("/api/status")
	if err != nil {
		return err
	}
	if *asJSON {
		_, err = os.Stdout.Write(append(raw, '\n'))
		return err
	}
	var st statusInfo
	if err := json.Unmarshal(raw, &st); err != nil {
		return err
	}
	exit := st.Exit
	if exit == "" {
		exit = "none"
	}
	fmt.Printf("出口      %s\n", exit)
	fmt.Printf("隧道      %s", st.State)
	if st.TunnelIF != "" {
		fmt.Printf(" (%s)", st.TunnelIF)
	}
	fmt.Println()
	profile, route := axisSelection()
	if route != "" && route != "profile" {
		profile = "AXIS Mesh"
	}
	if profile == "" {
		profile = "—"
	}
	fmt.Printf("配置      %s\n", profile)
	if st.LastHandshake != "" {
		fmt.Printf("最近握手  %s\n", st.LastHandshake)
	}
	network := "外部网络"
	if st.TrustedNetwork {
		network = "受信任网络（在家）"
	}
	if st.Gateway != nil && st.Gateway.IP != "" {
		network += "，网关 " + st.Gateway.IP
	}
	fmt.Printf("网络      %s\n", network)
	if st.Paused {
		fmt.Println("守护      已暂停")
	}
	if r, err := loadRouter(); err == nil && r != nil {
		fmt.Printf("路由器    %s\n", r.describe())
	}
	return nil
}

func cmdExit(args []string) error {
	if len(args) == 0 {
		raw, err := apiGet("/api/exit")
		if err != nil {
			return err
		}
		var res struct {
			Exit      string   `json:"exit"`
			Available []string `json:"available"`
		}
		if err := json.Unmarshal(raw, &res); err != nil {
			return err
		}
		fmt.Printf("%s（可用：%s）\n", res.Exit, strings.Join(res.Available, ", "))
		return nil
	}
	target := strings.ToLower(args[0])
	switch target {
	case "ax":
		target = "axis"
	case "mh", "clash":
		target = "mihomo"
	}
	if target != "axis" && target != "mihomo" {
		return fmt.Errorf("仅支持 axis 或 mihomo")
	}
	if target == "mihomo" {
		// 和 App 一样：切过去之前先把路由器上的最新配置同步过来；同步失败但已有旧配置时照样切
		if err := syncMihomo(false); err != nil {
			fmt.Fprintln(os.Stderr, "提示：同步路由器配置失败，沿用上次同步的配置：", err)
		}
	}
	if _, err := apiPost("/api/exit", map[string]string{"exit": target}); err != nil {
		return err
	}
	fmt.Println("出口已切到", target)
	return nil
}

func axisSelection() (string, string) {
	var info struct{ Active, Route string }
	data, err := apiGet("/api/axis")
	if err == nil {
		_ = json.Unmarshal(data, &info)
	}
	return info.Active, info.Route
}
func cmdProfile(args []string) error {
	if len(args) == 0 {
		args = []string{"list"}
	}
	switch args[0] {
	case "list":
		raw, err := apiGet("/api/profiles")
		if err != nil {
			return err
		}
		var names []string
		if err := json.Unmarshal(raw, &names); err != nil {
			return err
		}
		sort.Strings(names)
		active, _ := axisSelection()
		for _, n := range names {
			mark := " "
			if n == active {
				mark = "*"
			}
			fmt.Println(mark, n)
		}
		return nil
	case "import":
		fs := flag.NewFlagSet("profile import", flag.ContinueOnError)
		name := fs.String("name", "", "配置名，默认取文件名")
		file, flags := splitPositional(args[1:])
		if err := fs.Parse(flags); err != nil {
			return err
		}
		if file == "" {
			return errors.New("用法: xtrim profile import <文件> [--name 名字]")
		}
		content, err := readInput(file)
		if err != nil {
			return err
		}
		if *name == "" {
			*name = strings.TrimSuffix(filepath.Base(file), filepath.Ext(file))
		}
		if _, err := apiPost("/api/profile/import", map[string]string{"name": *name, "content": string(content)}); err != nil {
			return err
		}
		fmt.Println("已导入", *name)
		return nil
	case "use":
		if len(args) < 2 {
			return errors.New("用法: xtrim profile use <名字>")
		}
		return useProfile(args[1])
	case "export":
		if len(args) < 2 {
			return errors.New("用法: xtrim profile export <名字>")
		}
		content, err := exportProfile(args[1])
		if err != nil {
			return err
		}
		fmt.Print(content)
		return nil
	case "delete":
		if len(args) < 2 {
			return errors.New("用法: xtrim profile delete <名字>")
		}
		if _, err := apiPost("/api/profile/delete", map[string]string{"name": args[1]}); err != nil {
			return err
		}
		fmt.Println("已删除", args[1])
		return nil
	}
	return fmt.Errorf("未知的 profile 子命令 %q", args[0])
}

func exportProfile(name string) (string, error) {
	raw, err := apiGet("/api/profile/export?name=" + urlQueryEscape(name))
	if err != nil {
		return "", err
	}
	var res struct {
		Content string `json:"content"`
	}
	if err := json.Unmarshal(raw, &res); err != nil {
		return "", err
	}
	return res.Content, nil
}

// useProfile 与 App 的「切换」相同：复制成 axis/default；隧道连着才重连。
func useProfile(name string) error {
	content, err := exportProfile(name)
	if err != nil {
		return err
	}
	if strings.TrimSpace(content) == "" {
		return fmt.Errorf("配置 %s 是空的", name)
	}
	if _, err := apiPost("/api/profile/import", map[string]string{"name": "axis/default", "content": content}); err != nil {
		return err
	}
	notify(notifyProfileChanged)
	raw, err := apiGet("/api/status")
	if err != nil {
		return err
	}
	var st statusInfo
	_ = json.Unmarshal(raw, &st)
	_, route := axisSelection()
	if st.Exit == "axis" && route == "profile" && strings.EqualFold(st.State, "connected") {
		if _, err := apiPost("/api/disconnect", nil); err != nil {
			return err
		}
		if _, err := apiPost("/api/connect", nil); err != nil {
			return err
		}
		fmt.Printf("已切换到 %s，并重新连接\n", name)
		return nil
	}
	fmt.Printf("已切换到 %s，下次连接 AXIS 时使用\n", name)
	return nil
}

// splitPositional 把第一个不以 - 开头的参数当作位置参数，其余交给 flag 解析（允许参数在文件名之后）。
func splitPositional(args []string) (string, []string) {
	var pos string
	var flags []string
	for i := 0; i < len(args); i++ {
		a := args[i]
		if pos == "" && !strings.HasPrefix(a, "-") {
			pos = a
			continue
		}
		flags = append(flags, a)
	}
	return pos, flags
}

func readInput(path string) ([]byte, error) {
	if path == "-" {
		return io.ReadAll(os.Stdin)
	}
	return os.ReadFile(path)
}

// readSecretLine 从标准输入读一行（密钥、密码不放在命令行参数里，免得进 shell 历史）。
func readSecretLine(prompt string) (string, error) {
	if fi, err := os.Stdin.Stat(); err == nil && fi.Mode()&os.ModeCharDevice != 0 {
		fmt.Fprint(os.Stderr, prompt)
		defer fmt.Fprintln(os.Stderr)
		return readNoEcho()
	}
	line, err := bufio.NewReader(os.Stdin).ReadString('\n')
	if err != nil && err != io.EOF {
		return "", err
	}
	return strings.TrimRight(line, "\r\n"), nil
}
