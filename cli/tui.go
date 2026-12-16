package main

import (
	"errors"
	"fmt"
	"golang.org/x/term"
	"os"
	"os/signal"
	"strings"
	"syscall"
	"time"
)

// Adapt CustHub src/mesh/tui.c's sel/top viewport, key bindings and
// buffered alternate-screen rendering. Keep selection by tunnel + public key.
type view struct {
	sel, top, scroll int
	mode, id, rate   string
}
type row struct {
	id, line string
	peer     *Peer
}

func rows(ts []Tunnel) []row {
	var out []row
	for _, t := range ts {
		if t.Error != "" {
			out = append(out, row{t.Name, t.Name + "  " + t.Error, nil})
			continue
		}
		if len(t.Peers) == 0 {
			out = append(out, row{t.Name, t.Name + "  No peers", nil})
		}
		for i := range t.Peers {
			p := &t.Peers[i]
			out = append(out, row{t.Name + "/" + p.Key, fmt.Sprintf("%-11.11s %-20.20s %-15.15s %11s %11s", t.Name, p.label(), p.age(), size(p.RX), size(p.TX)), p})
		}
	}
	return out
}
func (v *view) key(k byte, n int) {
	switch k {
	case 'k', 'A':
		if v.mode != "" {
			v.scroll = max(0, v.scroll-1)
		} else {
			v.sel = max(0, v.sel-1)
			v.id = ""
		}
	case 'j', 'B':
		if v.mode != "" {
			v.scroll++
		} else {
			v.sel = max(0, min(n-1, v.sel+1))
			v.id = ""
		}
	case 'p':
		if v.mode == "Paths" {
			v.mode = ""
		} else {
			v.mode = "Paths"
		}
		v.scroll = 0
	case '\r', '\n':
		if v.mode != "" {
			v.mode = ""
		} else {
			v.mode = "Details"
		}
		v.scroll = 0
	case 'b', 127:
		v.mode = ""
		v.scroll = 0
	}
}
func (v *view) frame(rs []row, w, h int, color bool) string {
	if w < 32 || h < 6 {
		return "\033[H\033[2JResize to 32x6 or press q"
	}
	area := h - 4
	var lines []string
	add := func(s string) { lines = append(lines, s[:min(w-1, len(s))]) }
	title := heading + time.Now().Format("15:04:05")
	if len(rs) == 0 {
		add(title)
		add("No running tunnels found.")
		add("Press m for actions or start a tunnel.")
	}
	if len(rs) > 0 {
		if v.id != "" {
			found := false
			for i, r := range rs {
				if r.id == v.id {
					v.sel = i
					found = true
					break
				}
			}
			if !found {
				v.mode = ""
				v.scroll = 0
			}
		}
		v.sel = min(v.sel, len(rs)-1)
		r := rs[v.sel]
		v.id = r.id
		add(fmt.Sprintf("%s    %d/%d    %s", title, v.sel+1, len(rs), v.rate))
		if r.peer == nil {
			v.mode = ""
		}
		if v.mode == "" {
			add("  Interface   Peer                 Handshake          Received        Sent")
			if v.sel < v.top {
				v.top = v.sel
			}
			if v.sel >= v.top+area {
				v.top = v.sel - area + 1
			}
			v.top = min(v.top, max(0, len(rs)-area))
			for i := v.top; i < min(len(rs), v.top+area); i++ {
				if i == v.sel {
					add("> " + rs[i].line)
					if color {
						lines[len(lines)-1] = "\033[7m" + lines[len(lines)-1] + "\033[0m"
					}
				} else {
					add("  " + rs[i].line)
				}
			}
		} else {
			add(v.mode + "  /  " + strings.Split(r.id, "/")[0] + "  " + r.peer.label())
			data := r.peer.details()
			if v.mode == "Paths" {
				data = r.peer.routes()
			}
			var wrapped []string
			for _, s := range data {
				for len(s) > 0 {
					end := min(w-1, len(s))
					wrapped = append(wrapped, s[:end])
					s = s[end:]
				}
			}
			v.scroll = min(v.scroll, max(0, len(wrapped)-area))
			for _, s := range wrapped[v.scroll:min(len(wrapped), v.scroll+area)] {
				add(s)
			}
		}
	}
	for len(lines) < h-2 {
		add("")
	}
	if w < 68 {
		add("m Menu  Enter Info  p Paths  q")
	} else {
		add("m Menu  q Quit  j/k Move  Enter Info  p Paths  b Back  r Refresh")
	}
	if color {
		lines[0] = "\033[1;36m" + lines[0] + "\033[0m"
		lines[len(lines)-1] = "\033[36m" + lines[len(lines)-1] + "\033[0m"
	}
	return "\033[H" + strings.Join(lines, "\033[K\r\n") + "\033[J"
}
func interactive() bool {
	return term.IsTerminal(int(os.Stdin.Fd())) && term.IsTerminal(int(os.Stdout.Fd()))
}

func tui(name string, color bool) error {
	if !interactive() {
		return errors.New("interactive terminal required; use axis status")
	}
	restore, e := console()
	if e != nil {
		return e
	}
	defer restore()
	stop := make(chan os.Signal, 1)
	signal.Notify(stop, os.Interrupt, syscall.SIGTERM, syscall.SIGHUP)
	defer signal.Stop(stop)
	old, e := term.MakeRaw(int(os.Stdin.Fd()))
	if e != nil {
		return e
	}
	defer term.Restore(int(os.Stdin.Fd()), old)
	fmt.Print("\033[?1049h\033[?25l\033[2J")
	defer fmt.Print("\033[0m\033[?25h\033[?1049l")
	// Request one byte at a time. Never compete with an editor or a foreground tunnel for stdin.
	keys := make(chan byte)
	request := make(chan struct{}, 1)
	defer close(request)
	go func() {
		var b [1]byte
		for range request {
			if _, err := os.Stdin.Read(b[:]); err != nil {
				close(keys)
				return
			}
			keys <- b[0]
		}
	}()
	request <- struct{}{}
	var menu panel
	var escape <-chan time.Time
	sequence := false
	completed := make(chan string, 1)
	tick := time.NewTicker(time.Second)
	defer tick.Stop()
	var v view
	var rs []row
	var prev time.Time
	// A slow service must never hold the terminal in raw mode on exit.
	type result struct {
		ts  []Tunnel
		err error
	}
	updates := make(chan result, 1)
	pending := false
	refresh := func() {
		if pending {
			return
		}
		pending = true
		go func() { ts, e := snapshot(name); updates <- result{ts, e} }()
	}
	refresh()
	for {
		w, h, _ := term.GetSize(int(os.Stdout.Fd()))
		if menu.page != "" {
			fmt.Print(menu.frame(w, h, color))
		} else if prev.IsZero() {
			fmt.Print("\033[H" + heading + "Loading...\033[J")
		} else {
			fmt.Print(v.frame(rs, w, h, color))
		}
		select {
		case sig := <-stop:
			// A foreground interrupt can arrive after Wait returns. The
			// keyboard is raw again, so a new Ctrl+C arrives as byte 3.
			if sig == os.Interrupt && (menu.page == "running" || menu.page == "result") && actions[menu.index].has("T") {
				if menu.page == "result" {
					menu.message = "Stopped."
				}
				continue
			}
			return nil
		case update := <-updates:
			pending = false
			next, now := rows(update.ts), time.Now()
			if update.err != nil {
				next = []row{{id: "error", line: "Cannot read local status. Check permissions and the interface name."}}
			}
			v.rate = rates(rs, next, now.Sub(prev))
			rs, prev = next, now
		case <-tick.C:
			if menu.page == "" {
				refresh()
			}
		case msg := <-completed:
			menu.page = "result"
			menu.message = msg
			refresh()
		case <-escape:
			escape = nil
			sequence = false
			if menu.page != "" && menu.page != "running" {
				menu.back()
			} else {
				v.key('b', len(rs))
			}
		case b, ok := <-keys:
			if !ok {
				return nil
			}
			k := int(b)
			if escape != nil {
				if !sequence && (b == '[' || b == 'O') {
					sequence = true
					request <- struct{}{}
					continue
				}
				escape = nil
				if sequence {
					sequence = false
					switch b {
					case 'A':
						k = upKey
					case 'B':
						k = downKey
					default:
						k = 0
					}
				} else if menu.page != "" && menu.page != "running" {
					menu.back()
				}
			}
			if k == 27 {
				escape = time.After(100 * time.Millisecond)
				request <- struct{}{}
				continue
			}
			if menu.page == "running" {
				request <- struct{}{}
				continue
			}
			if menu.page != "" {
				if menu.key(k) {
					args := menu.argv()
					if actions[menu.index].has("T") {
						msg, e := runAttached(actions[menu.index], args, old, stop)
						if e != nil {
							return e
						}
						completed <- msg
					} else {
						go func() { completed <- invoke(args, false) }()
					}
				}
				if menu.page == "" {
					fmt.Print("\033[?25l")
					refresh()
				}
			} else {
				switch k {
				case 'q', 3:
					return nil
				case 'm':
					menu.open(v.id, rs, name)
				case 'r':
					refresh()
				case upKey:
					v.key('k', len(rs))
				case downKey:
					v.key('j', len(rs))
				default:
					v.key(byte(k), len(rs))
				}
			}
			request <- struct{}{}
		}
	}
}

func rates(old, next []row, d time.Duration) string {
	if d <= 0 {
		return ""
	}
	prev := map[string]*Peer{}
	for _, r := range old {
		prev[r.id] = r.peer
	}
	var rx, tx uint64
	seen := false
	for _, r := range next {
		a, b := prev[r.id], r.peer
		if a == nil || b == nil || b.RX < a.RX || b.TX < a.TX {
			continue
		}
		rx += b.RX - a.RX
		tx += b.TX - a.TX
		seen = true
	}
	if !seen {
		return ""
	}
	return fmt.Sprintf("RX %s/s    TX %s/s", size(uint64(float64(rx)/d.Seconds())), size(uint64(float64(tx)/d.Seconds())))
}

// Only called while the keyboard reader is parked. The CLI child needs
// normal terminal settings for its editor and foreground signal handling.
func runAttached(a action, args []string, old *term.State, stop <-chan os.Signal) (string, error) {
	fmt.Print("\033[0m\033[?25h\033[?1049l")
	fd := int(os.Stdin.Fd())
	if e := term.Restore(fd, old); e != nil {
		return "", e
	}
	fmt.Println(heading + a.label)
	msg := invoke(args, true)
	// Ctrl+C sent to a foreground job also reaches this process.
	select {
	case sig := <-stop:
		if sig != os.Interrupt {
			return "", errors.New("terminal session ended")
		}
		msg = "Stopped."
	default:
	}
	if _, e := term.MakeRaw(fd); e != nil {
		return "", e
	}
	fmt.Print("\033[?1049h\033[?25l\033[2J")
	return msg, nil
}
