package main

import (
	"fmt"
	"net"
	"os"
	"os/exec"
	"runtime"
	"strings"
	"unicode"
	"unicode/utf8"

	"github.com/rivo/uniseg"
)

// Like CustHub's terminal, collect arguments, then invoke our own executable.
// Keep each answer a single argv element, including paths with spaces.
type action struct {
	key            byte
	label, command string
	fields         []string
	flags          string // ! confirm, T hand terminal to child, J JSON available
}

const (
	iface       = "Interface (blank for all)"
	serviceName = "Installed service name"
	profile     = "Configuration file"
	public      = "Peer public key"
	prefixKey   = "Peer public key or unique prefix"
	address     = "IP address"
)

var actions = []action{
	{'s', "Tunnel status", "status", []string{iface}, "J"},
	{'v', "Full tunnel details", "show", []string{iface}, "J"},
	{'i', "Local addresses", "ip", []string{iface}, "J"},
	{'p', "All paths", "paths", []string{iface}, "J"},
	{'w', "Watch status (Ctrl+C to return)", "watch", []string{iface}, "T"},
	{'t', "Ping an IP address", "ping", []string{address}, ""},
	{'n', "Check local UDP routes", "netcheck", []string{iface}, ""},
	{'d', "Diagnose tunnels", "doctor", []string{iface}, "J"},
	{'l', "Service logs", "logs", []string{serviceName}, ""},
	{'u', "Start service", "up", []string{serviceName}, "!"},
	{'x', "Stop service", "down", []string{serviceName}, "!"},
	{'r', "Restart service", "restart", []string{serviceName}, "!"},
	{'f', "Run tunnel in foreground (Ctrl+C to stop)", "up -f", []string{profile}, "!T"},
	{'o', "List peers", "peer list", []string{iface}, "J"},
	{'h', "Show peer", "peer show", []string{prefixKey, iface}, "J"},
	{'F', "Show PQ card fingerprint", "fingerprint", []string{"Public card (.pub)"}, ""},
	{'P', "Create signed pairing file", "pair", []string{profile, "Verified peer card (.pub)", "New pairing file"}, "!"},
	{'a', "Add paired peer", "peer add", []string{profile, "Verified peer card (.pub)", "Pairing file", "Allowed network (CIDR)", "Endpoint HOST:PORT (optional)"}, "!"},
	{'z', "Remove peer from configuration", "peer remove", []string{profile, public}, "!"},
	{'c', "Preview configuration (secrets hidden)", "config", []string{profile}, ""},
	{'e', "Edit configuration", "config edit", []string{profile}, "!T"},
	{'I', "Initialize PQ profile and public card", "init", []string{"New configuration file"}, "!"},
	{'g', "Generate private key", "genkey", []string{"New private key file"}, "!"},
	{'y', "Read public key", "pubkey", []string{"Private key file"}, ""},
	{'G', "Generate preshared key", "genpsk", []string{"New preshared key file"}, "!"},
	{'V', "Version", "version", nil, ""},
	{'?', "Command help", "help", nil, ""},
}

const meshHome = "Private Mesh directory (optional)"
const meshNetwork = "Signed network directory"
const meshLan = "Trusted LAN adapter (optional)"
const meshSeed = "Member seed IP@address (optional)"
const meshAssist = "Offer relay on address (optional)"
const moreCards = "Another member card (optional)"

func init() {
	if runtime.GOOS != "linux" {
		return
	}
	actions = append(actions,
		action{'M', "Mesh commands", "mesh", nil, ""},
		action{'N', "Create Mesh member card", "mesh init", []string{meshHome, "Private IPv4 address"}, "!"},
		action{'H', "Create Mesh hub card", "mesh hub-init", []string{meshHome, "Hub IP addresses (comma separated)"}, "!"},
		action{'S', "Sign Mesh network", "mesh sign", []string{meshHome, "Output directory", "First member card", "Second member card", moreCards, "Hub card (optional)", "Membership version (optional)"}, "!"},
		action{'C', "Verify Mesh network", "mesh verify", []string{meshNetwork}, ""},
		action{'L', "Connect Mesh", "mesh connect", []string{meshHome, "Signed network directory (optional)", meshLan, meshSeed, meshAssist}, "!T"},
		action{'B', "Run Mesh hub", "mesh hub", []string{meshHome, meshNetwork}, "!T"},
	)
}

func (a action) has(flag string) bool { return strings.Contains(a.flags, flag) }

type panel struct {
	page                string
	index, step, offset int
	args                []string
	value, message      string
	defaults            map[string]string
	json                bool
}

func (m *panel) open(id string, rs []row, name string) {
	m.page = "menu"
	m.defaults = map[string]string{iface: name, serviceName: "axis"}
	for _, r := range rs {
		if r.id != id {
			continue
		}
		m.defaults[iface], _, _ = strings.Cut(id, "/")
		if p := r.peer; p != nil {
			m.defaults[public] = p.Key
			m.defaults[prefixKey] = p.Key
			for _, s := range p.Allowed {
				if ip, network, e := net.ParseCIDR(s); e == nil {
					if bits, total := network.Mask.Size(); bits == total {
						m.defaults[address] = ip.String()
						break
					}
				}
			}
		}
		break
	}
}
func (m *panel) advance() bool {
	a := actions[m.index]
	m.offset = 0
	if m.step < len(a.fields) {
		m.page = "input"
		m.value = m.defaults[a.fields[m.step]]
		if a.command == "peer add" && a.fields[m.step] == public {
			m.value = ""
		}
		return false
	}
	if a.has("!") {
		m.page = "confirm"
		m.value = ""
		return false
	}
	m.page = "running"
	return true
}
func (m *panel) start() bool {
	m.step = 0
	m.message = ""
	m.args = strings.Fields(actions[m.index].command)
	return m.advance()
}
func (m *panel) argv() []string {
	if m.json && actions[m.index].has("J") {
		return append(m.args, "--json")
	}
	return m.args
}
func (m *panel) back() {
	if m.page == "menu" {
		m.page = ""
	} else {
		m.page = "menu"
	}
	m.message = ""
	m.offset = 0
}

// Negative key codes keep arrows distinct from literal letters in file names.
const (
	upKey   = -1
	downKey = -2
)

func (m *panel) key(k int) bool {
	if k == 27 || k == 3 {
		m.back()
		return false
	}
	switch m.page {
	case "menu":
		switch k {
		case 'q', 'b', 'm':
			m.back()
		case upKey, 'k':
			m.index = max(0, m.index-1)
		case downKey, 'j':
			m.index = min(len(actions)-1, m.index+1)
		case 'J':
			m.json = !m.json
		case 13, 10:
			return m.start()
		default:
			for i, a := range actions {
				if int(a.key) == k {
					m.index = i
					return m.start()
				}
			}
		}
	case "result":
		switch k {
		case upKey, 'k':
			m.offset = max(0, m.offset-1)
		case downKey, 'j':
			m.offset++
		case 'q', 'b', 13, 10:
			m.back()
		}
	case "input", "confirm":
		switch k {
		case 8, 127:
			_, n := utf8.DecodeLastRuneInString(m.value)
			m.value = m.value[:len(m.value)-n]
		case 21:
			m.value = ""
		case 13, 10:
			val := strings.TrimSpace(m.value)
			if m.page == "confirm" {
				if val == "y" {
					m.page = "running"
					return true
				}
				m.back()
				return false
			}
			field := actions[m.index].fields[m.step]
			if val == "" && field != iface && !strings.HasSuffix(field, "(optional)") {
				m.message = "A value is required."
				return false
			}
			if strings.HasPrefix(val, "--") || !utf8.ValidString(val) {
				m.message = "Invalid value."
				return false
			}
			if val != "" {
				switch field {
				case meshHome:
					m.args = append([]string{"mesh", "--home", val}, m.args[1:]...)
				case meshLan:
					m.args = append(m.args, "--lan", val)
				case meshSeed:
					m.args = append(m.args, "--seed", val)
				case meshAssist:
					m.args = append(m.args, "--assist", val)
				case moreCards:
					m.args = append(m.args, val)
					m.value, m.message = "", ""
					return false
				case "Hub card (optional)":
					m.args = append(m.args, "--hub", val)
				case "Membership version (optional)":
					m.args = append(m.args, "--version", val)
				default:
					m.args = append(m.args, val)
				}
			}
			m.message = ""
			m.step++
			return m.advance()
		default:
			if k >= 32 && k <= 255 && len(m.value) < 4096 {
				m.value += string([]byte{byte(k)})
			}
		}
	}
	return false
}

// Never replay terminal escapes from logs, file names or child diagnostics.
func wrap(s string, w int) []string {
	var lines []string
	clean := strings.Map(func(r rune) rune {
		if r == '\n' || unicode.IsPrint(r) {
			return r
		}
		return ' '
	}, s)
	for _, line := range strings.Split(clean, "\n") {
		start, width := 0, 0
		g := uniseg.NewGraphemes(line)
		for g.Next() {
			i, _ := g.Positions()
			if width+g.Width() > w {
				lines = append(lines, line[start:i])
				start = i
				width = 0
			}
			width += g.Width()
		}
		lines = append(lines, line[start:])
	}
	return lines
}
func (m *panel) frame(w, h int, color bool) string {
	if w < 32 || h < 7 {
		return "\033[H\033[2JResize to 32x7 or press Esc"
	}
	w--
	area := h - 3
	a := actions[m.index]
	title := heading + a.label
	hint := "Enter Back   j/k Scroll"
	var body []string
	cursor := ""
	switch m.page {
	case "menu":
		title = heading + "Actions"
		if m.json {
			title += "   JSON on"
		}
		hint = "Esc Back  Enter Select  j/k Move  J Toggle JSON"
		if w < 48 {
			hint = "Esc Back  j/k Move  Enter OK"
		}
		title += fmt.Sprintf("  %d/%d", m.index+1, len(actions))
		m.offset = max(0, min(m.index-area/2, len(actions)-area))
		for i, opt := range actions {
			prefix := "  "
			if i == m.index {
				prefix = "> "
			}
			s := wrap(fmt.Sprintf("%s%c  %s", prefix, opt.key, opt.label), w)[0]
			if i == m.index && color {
				s = "\033[7m" + s + "\033[0m"
			}
			body = append(body, s)
		}
	case "input", "confirm":
		hint = "Esc Cancel  Enter OK  Ctrl+U Clear"
		if w < 35 {
			hint = "Esc Back  Enter OK  ^U Clear"
		}
		prompt := "Type y and press Enter to confirm"
		if m.page == "input" {
			prompt = a.fields[m.step]
		}
		body = wrap("axis "+strings.Join(m.argv(), " "), w)
		if m.message != "" {
			body = append(body, m.message)
		}
		body = append(body, wrap(prompt, w)...)
		body = append(body, wrap("> "+m.value, w)...)
		m.offset = max(0, len(body)-area)
		cursor = fmt.Sprintf("\033[%d;%dH\033[?25h", min(len(body), area)+2, uniseg.StringWidth(body[len(body)-1])+1)
	case "running":
		body = []string{"Running..."}
		hint = "Please wait"
	case "result":
		body = wrap(m.message, w)
	}
	m.offset = min(m.offset, max(0, len(body)-area))
	head := wrap(title, w)[0]
	if color {
		head = "\033[1;36m" + head + "\033[0m"
	}
	lines := []string{head, ""}
	lines = append(lines, body[m.offset:min(len(body), m.offset+area)]...)
	for len(lines) < h-1 {
		lines = append(lines, "")
	}
	lines = append(lines, wrap(hint, w)[0])
	return "\033[?25l\033[H" + strings.Join(lines, "\033[K\r\n") + "\033[K" + cursor
}

// Cap retained output while continuing to drain both child pipes.
type capture struct {
	buf       strings.Builder
	truncated bool
}

func (c *capture) Write(b []byte) (int, error) {
	n := min(len(b), (256<<10)-c.buf.Len())
	c.buf.Write(b[:n])
	if n < len(b) {
		c.truncated = true
	}
	return len(b), nil
}
func invoke(args []string, terminal bool) string {
	exe, e := os.Executable()
	if e != nil {
		return e.Error()
	}
	child := exec.Command(exe, args...)
	var out capture
	if terminal {
		child.Stdin = os.Stdin
		child.Stdout = os.Stdout
		child.Stderr = os.Stderr
	} else {
		child.Stdout = &out
		child.Stderr = &out
	}
	e = child.Run()
	if terminal && interrupted(child.ProcessState) {
		return "Stopped."
	}
	text := strings.TrimSpace(out.buf.String())
	if out.truncated {
		text += "\nOutput truncated."
	}
	if e != nil {
		if text == "" {
			text = e.Error()
		}
		return "Failed\n" + text
	}
	if text == "" {
		text = "Done."
	}
	if args[0] == "peer" && (args[1] == "add" || args[1] == "remove") {
		text += "\nConfiguration updated. Restart to apply."
	}
	return text
}
