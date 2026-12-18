typedef struct {
    char key;
    char *name, *command, *flags, *fields[8];
} Action;
#include "menu.h"
static int width, height, colors;
static volatile sig_atomic_t quitting;
static void stop_ui(int sig) { quitting = sig; }
#ifdef _WIN32
static HANDLE input, output;
static DWORD oldin, oldout;
static int init_console(void) {
    input = GetStdHandle(STD_INPUT_HANDLE);
    output = GetStdHandle(STD_OUTPUT_HANDLE);
    return !GetConsoleMode(input, &oldin) || !GetConsoleMode(output, &oldout);
}
static void raw(int enable) {
    SetConsoleMode(input, enable ? oldin & ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT)
                                 : oldin);
    SetConsoleMode(output, enable ? oldout | ENABLE_VIRTUAL_TERMINAL_PROCESSING : oldout);
}
static int keypress(int ms) {
    ULONGLONG end = GetTickCount64() + ms;
    while (!_kbhit()) {
        if (quitting)
            return 3;
        if (ms >= 0 && GetTickCount64() >= end)
            return -1;
        Sleep(15);
    }
    int c = _getch();
    if (c == 224 || !c) {
        int k = _getch();
        return k == 72 ? -2 : k == 80 ? -3 : 0;
    }
    return c;
}
#else
static struct termios saved;
static int init_console(void) { return tcgetattr(0, &saved); }
static void raw(int enable) {
    struct termios mode = saved;
    if (enable)
        cfmakeraw(&mode);
    tcsetattr(0, TCSANOW, &mode);
}
static int read_key(int ms) {
    struct pollfd p = {0, POLLIN, 0};
    unsigned char c;
    int r = poll(&p, 1, ms);
    if (r == 0)
        return -1;
    if (r < 0 || read(0, &c, 1) != 1) {
        quitting = 1;
        return 3;
    }
    return c;
}
static int keypress(int ms) {
    if (quitting)
        return 3;
    int c = read_key(ms);
    if (c != 27)
        return c;
    if (read_key(60) == '[') {
        int k = read_key(60);
        return k == 'A' ? -2 : k == 'B' ? -3 : 0;
    }
    return 27;
}
#endif
static void dimensions(void) {
    width = 80;
    height = 24;
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(output, &info)) {
        width = info.srWindow.Right - info.srWindow.Left + 1;
        height = info.srWindow.Bottom - info.srWindow.Top + 1;
    }
#else
    struct winsize w;
    if (!ioctl(1, TIOCGWINSZ, &w) && w.ws_col && w.ws_row) {
        width = w.ws_col;
        height = w.ws_row;
    }
#endif
    if (height < 5)
        height = 5;
}
static void enter_screen(void) {
    raw(1);
    fputs("\033[?1049h\033[?25l", stdout);
    fflush(stdout);
}
static void leave_screen(void) {
    fputs("\033[0m\033[?25h\033[?1049l", stdout);
    fflush(stdout);
    raw(0);
}
static void line(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char b[8192];
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    for (int i = 0; b[i] && i < width - 1; i++)
        putchar((unsigned char)b[i] < 32 || b[i] == 127 ? ' ' : b[i]);
    fputs("\033[K\r\n", stdout);
}
static void title(const char *s) {
    dimensions();
    printf("\033[H\033[2J%s", colors ? "\033[1;36m" : "");
    line("AXIS  /  %s", s);
    if (colors)
        printf("\033[0m");
}
static void footer(const char *s) {
    printf("\033[%d;1H%.*s\033[K", height, width - 1, s);
    fflush(stdout);
}
static char *prompt(char *label, char *def) {
    char b[4097];
    snprintf(b, sizeof b, "%s", def);
    size_t n = strlen(b);
    title("Actions");
    line("%s", label);
    footer("Enter Continue    Ctrl+U Clear    Esc Cancel");
    for (;;) {
        printf("\033[4;1H> %s\033[K",
               b + (n > (size_t)(width > 4 ? width - 4 : 0) ? n - (width > 4 ? width - 4 : 0) : 0));
        fflush(stdout);
        int c = keypress(-1);
        if (c == 27 || c == 3)
            return NULL;
        if (c == 10 || c == 13) {
            char *s = trim(b);
            if (!strncmp(s, "--", 2)) {
                footer("Invalid value. Press Esc to cancel.");
                continue;
            }
            if (!*s && !strstr(label, "optional") && !strstr(label, "blank") && !strstr(label, "Type y")) {
                footer("A value is required.");
                continue;
            }
            return copy(s);
        }
        if (c == 21)
            n = 0;
        if ((c == 127 || c == 8) && n) {
            n--;
            while (n && ((unsigned char)b[n] & 192) == 128)
                n--;
        }
        if (c >= 32 && c != 127 && n < sizeof b - 1)
            b[n++] = c;
        b[n] = 0;
    }
}
static void result_view(char *text, int rc) {
    char **lines = NULL;
    int n = 0, offset = 0;
    char *ctx;
    for (char *l = strtok_r(text, "\n", &ctx); l; l = strtok_r(NULL, "\n", &ctx)) {
        while (*l) {
            append(lines, n);
            lines[n - 1] = l;
            int limit = width > 2 ? width - 1 : 1;
            if (strlen(l) <= (size_t)limit)
                break;
            l += limit;
        }
    }
    for (;;) {
        title(rc ? "Action failed" : "Action complete");
        if (!n)
            line("%s", rc ? "Failed." : "Done.");
        for (int i = offset; i < n && i - offset < height - 2; i++)
            line("%s", lines[i]);
        footer("Enter Back    j/k Scroll");
        int c = keypress(-1);
        if (c == 3 || c == 27 || c == 13 || c == 10 || c == 'b' || c == 'q')
            break;
        if ((c == 'j' || c == -3) && offset + height - 2 < n)
            offset++;
        if ((c == 'k' || c == -2) && offset)
            offset--;
    }
    free(lines);
}
static void action(const Action *m, int json, char *iface, Peer *p) {
    enum { MAX_ARGS = 256, OUTPUT = 256 * 1024 };
    char *v[MAX_ARGS] = {self}, *owned[MAX_ARGS], cmd[64];
    int n = 1, allocated = 0;
    snprintf(cmd, sizeof cmd, "%s", m->command);
    char *ctx;
    for (char *s = strtok_r(cmd, " ", &ctx); s; s = strtok_r(NULL, " ", &ctx))
        v[n++] = s;
    for (int i = 0; m->fields[i]; i++) {
        char *f = m->fields[i], *def = "", ip[INET6_ADDRSTRLEN] = {0};
        if (strstr(f, "Interface ("))
            def = iface;
        if (eq(f, "Installed service name"))
            def = "axis";
        if (p && strstr(f, "Peer public key"))
            def = p->key;
        if (p && eq(f, "IP address"))
            for (int j = 0; j < p->na; j++) {
                Prefix net;
                if (prefix(p->allowed[j], &net) && net.bits == (net.family == AF_INET ? 32 : 128)) {
                    inet_ntop(net.family, net.ip, ip, sizeof ip);
                    def = ip;
                    break;
                }
            }
        char *s = prompt(f, def);
        if (!s)
            goto done;
        owned[allocated++] = s;
        if (!*s)
            continue;
        if (n >= MAX_ARGS - 4 || allocated >= MAX_ARGS - 2)
            goto done;
        if (strstr(f, "Private Mesh directory")) {
            memmove(v + 4, v + 2, (n - 2) * sizeof *v);
            v[2] = "--home";
            v[3] = s;
            n += 2;
            continue;
        }
        if (strstr(f, "Trusted LAN"))
            v[n++] = "--lan";
        if (strstr(f, "Member relay IP")) {
            if (eq(s, "share")) {
                v[n++] = "--share-relay";
                continue;
            }
            v[n++] = "--via-member";
        }
        if (strstr(f, "Member seed"))
            v[n++] = "--seed";
        if (strstr(f, "Offer relay"))
            v[n++] = "--assist";
        if (strstr(f, "Hub card ("))
            v[n++] = "--hub";
        if (strstr(f, "Membership version"))
            v[n++] = "--version";
        v[n++] = s;
        if (strstr(f, "Another member card"))
            i--;
    }
    if (strchr(m->flags, '!')) {
        char *a = prompt("Type y and press Enter to confirm", "");
        if (!a)
            goto done;
        int yes = !strcasecmp(a, "y");
        free(a);
        if (!yes)
            goto done;
    }
    if (json && strchr(m->flags, 'J'))
        v[n++] = "--json";
    v[n] = NULL;
    char *out = resize(NULL, OUTPUT + 1);
    out[0] = 0;
    int rc;
    if (strchr(m->flags, 'T')) {
        leave_screen();
        signal(SIGINT, SIG_IGN);
        rc = run(v);
        signal(SIGINT, stop_ui);
        enter_screen();
        if (rc == 130) {
            strcpy(out, "Interrupted.");
            rc = 0;
        }
    } else
        rc = child(v, out, OUTPUT + 1, 1, -1);
    if (!quitting)
        result_view(out, rc);
    free(out);
done:
    for (int j = 0; j < allocated; j++)
        free(owned[j]);
}
static void actions(char *iface, Peer *p) {
    int sel = 0, json = 0;
    while (!quitting) {
        title("Actions");
        int start = sel > height - 3 ? sel - height + 3 : 0;
        for (int i = start; i < (int)lenof(menu) && i < start + height - 2; i++)
            line("%c %c   %s", i == sel ? '>' : ' ', menu[i].key, menu[i].name);
        footer(json ? "Enter Run    J JSON on    b Back" : "Enter Run    J JSON off    b Back");
        int c = keypress(-1);
        if (c == 3 || c == 27 || c == 'q' || c == 'b' || c == 'm')
            return;
        if (c == 'J') {
            json = !json;
            continue;
        }
        if (c == 'j' || c == -3) {
            if (sel + 1 < (int)lenof(menu))
                sel++;
            continue;
        }
        if (c == 'k' || c == -2) {
            if (sel)
                sel--;
            continue;
        }
        if (c != 10 && c != 13) {
            int i = 0;
            while (i < (int)lenof(menu) && menu[i].key != c)
                i++;
            if (i == (int)lenof(menu))
                continue;
            sel = i;
        }
        action(menu + sel, json, iface, p);
    }
}
typedef struct {
    Tunnel *t;
    Peer *p;
} Row;
static int dashboard(char *name, int color) {
    if (!isatty(0) || !isatty(1) || init_console())
        return error("interactive terminal required");
    colors = color;
    signal(SIGINT, stop_ui);
    signal(SIGTERM, stop_ui);
#ifndef _WIN32
    signal(SIGHUP, stop_ui);
    signal(SIGPIPE, SIG_IGN);
#endif
    enter_screen();
    int sel = 0, mode = 0, offset = 0, rc = 0;
    char prev[512] = "", rates[128] = "";
    Count rx = 0, tx = 0;
    time_t when = 0;
    while (!quitting) {
        Snapshot snap = {0};
        if (snapshot(&snap, name)) {
            rc = 1;
            break;
        }
        Row *rows = NULL;
        int n = 0;
        for (int i = 0; i < snap.n; i++) {
            Tunnel *t = snap.items + i;
            for (int j = 0; j < t->np || !j; j++) {
                Row *r = append(rows, n);
                r->t = t;
                r->p = t->np ? t->peers + j : NULL;
            }
        }
        if (sel >= n)
            sel = n ? n - 1 : 0;
        Peer *p = n ? rows[sel].p : NULL;
        Tunnel *t = n ? rows[sel].t : NULL;
        if (!p)
            mode = 0;
        char buf[48], id[512];
        snprintf(id, sizeof id, "%s/%s", t ? t->name : "", p ? p->key : "");
        time_t now = time(NULL);
        if (!eq(id, prev) || !p || p->rx < rx || p->tx < tx)
            rates[0] = 0;
        else if (now > when)
            snprintf(rates, sizeof rates, "RX %.1f KiB/s   TX %.1f KiB/s",
                     (p->rx - rx) / 1024. / (now - when), (p->tx - tx) / 1024. / (now - when));
        if (now > when || !eq(id, prev)) {
            when = now;
            rx = p ? p->rx : 0;
            tx = p ? p->tx : 0;
            strcpy(prev, id);
        }
        if (!mode) {
            title("Peers");
            line("  Interface     Peer                     Handshake       Received    Sent");
            if (!n)
                line("No running tunnels found.");
            int start = sel > height - 5 ? sel - height + 5 : 0;
            for (int i = start; i < n && i < start + height - 4; i++) {
                Peer *q = rows[i].p;
                Tunnel *u = rows[i].t;
                if (q)
                    line("%c %-12.12s  %-23.23s  %-14s  %llu B   %llu B", i == sel ? '>' : ' ', u->name,
                         label(q), age(q, buf), q->rx, q->tx);
                else
                    line("%c %s  %s", i == sel ? '>' : ' ', u->name, u->err ? u->err : "No peers");
            }
            line("%s", rates);
        } else {
            title(mode == 2 ? "Paths  /  Selected peer" : "Peer details");
            if (mode == 1) {
                line("Public key  %s", p->key);
                line("Interface   %s  UDP %llu", t->name, t->port);
                line("Endpoint    %s", p->endpoint);
                line("Protocol    v%llu  Keepalive %llus", p->proto, p->keep);
                line("Handshake   %s", age(p, buf));
                line("Received    %llu B   Sent %llu B", p->rx, p->tx);
                line("%s", rates);
            }
            int count = mode == 1 ? p->na : p->np;
            if (!count)
                line(mode == 1 ? "No allowed networks" : "No path samples");
            for (int i = offset; i < count && i - offset < height - (mode == 1 ? 9 : 2); i++)
                if (mode == 1)
                    line("Allowed     %s", p->allowed[i]);
                else
                    line("%s   %.2f ms   %s", p->paths[i].state, p->paths[i].rtt / 1000.,
                         p->paths[i].endpoint);
        }
        footer("m Menu   Enter Details   p Paths   j/k Move   b Back   r Refresh   q Quit");
        int c = keypress(1000);
        if (c == 'q' || c == 3)
            quitting = 1;
        else if (c == 'm')
            actions(t ? t->name : name, p);
        else if (c == 'b' || c == 27) {
            mode = 0;
            offset = 0;
        } else if (p && (c == 13 || c == 10 || c == 'p')) {
            mode = c == 'p' ? 2 : 1;
            offset = 0;
        } else if (c == -3 || c == 'j') {
            if (mode) {
                if (offset + 1 < (mode == 1 ? p->na : p->np))
                    offset++;
            } else if (sel + 1 < n)
                sel++;
        } else if (c == -2 || c == 'k') {
            if (mode) {
                if (offset)
                    offset--;
            } else if (sel)
                sel--;
        }
        free(rows);
        release_snapshot(&snap);
    }
    leave_screen();
    return rc;
}
