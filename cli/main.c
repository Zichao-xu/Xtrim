// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// The terminal owns presentation and process control. The AXIS engine
// owns credentials, pairing, validation and all tunnel operations.
// Both it and Mesh are linked in: xtrim axis ... and xtrim mesh ...
#define _GNU_SOURCE
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <bcrypt.h>
#include <io.h>
#include <process.h>
#include <conio.h>
#define strtok_r strtok_s
#define strcasecmp _stricmp
#define PLATFORM "windows"
#define SUFFIX ".exe"
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <termios.h>
#include <dirent.h>
#include <poll.h>
#ifdef __APPLE__
#include <sys/random.h>
#include <mach-o/dyld.h>
#define PLATFORM "darwin"
#else
#define PLATFORM "linux"
#endif
#define SUFFIX ""
#endif
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <limits.h>
#include <time.h>
#include <signal.h>
#include <errno.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include "help.h"
#ifndef VERSION
#define VERSION "dev"
#endif
#ifndef AXIS_VERSION
#define AXIS_VERSION "dev"
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
#define CPU "arm64"
#else
#define CPU "amd64"
#endif
#define eq(a, b) (strcmp((a), (b)) == 0)
#define lenof(a) (sizeof(a) / sizeof *(a))
#define args(...) ((char *[]){__VA_ARGS__, NULL})
static char self[4096];
int axis_main(int argc, char **argv); // engine.c
#include "../mesh/native/client.h"
static int error(const char *msg) {
    fprintf(stderr, "Xtrim: %s\n", msg);
    return 1;
}
static int bad(void) { return error("invalid arguments, run xtrim help"); }
static void *resize(void *old, size_t n) {
    void *p = realloc(old, n);
    if (!p) {
        perror("allocation");
        exit(1);
    }
    return p;
}
static char *copy(const char *s) { return strcpy(resize(NULL, strlen(s) + 1), s); }
static int name_ok(const char *s) {
    return *s && (isalnum((unsigned char)*s) || *s == '_') &&
           strlen(s) == strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-");
}
static int hexstr(const char *s) { return *s && strlen(s) == strspn(s, "0123456789abcdef"); }
static char *trim(char *s) {
    s += strspn(s, " \t\r\n");
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1]))
        s[--n] = 0;
    return s;
}
static void quote(const char *s) {
    putchar('"');
    for (; *s; s++) {
        unsigned char c = *s;
        if (c == '"' || c == '\\')
            putchar('\\');
        if (c < 32 || c >= 127)
            printf("\\u%04x", c);
        else
            putchar(c);
    }
    putchar('"');
}
static int paths_init(void) {
#ifdef _WIN32
    DWORD n = GetModuleFileNameA(NULL, self, sizeof self);
    if (!n || n >= sizeof self)
        return 1;
#else
    char path[sizeof self];
#ifdef __APPLE__
    uint32_t size = sizeof path;
    if (_NSGetExecutablePath(path, &size))
        return 1;
#else
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1);
    if (n < 1 || (size_t)n >= sizeof path - 1)
        return 1;
    path[n] = 0;
#endif
    if (!realpath(path, self))
        return 1;
#endif
    return 0;
}
#ifdef _WIN32
// Quote argv for the Windows CRT, without invoking a command shell.
static char *winarg(const char *a) {
    char *out = resize(NULL, strlen(a) * 2 + 3), *p = out;
    *p++ = '"';
    for (;;) {
        size_t n = strspn(a, "\\");
        a += n;
        if (!*a || *a == '"')
            n *= 2;
        while (n--)
            *p++ = '\\';
        if (!*a)
            break;
        if (*a == '"')
            *p++ = '\\';
        *p++ = *a++;
    }
    *p++ = '"';
    *p = 0;
    return out;
}
#endif
// Drain beyond the limit so verbose children never block on the pipe.
static int child(char **v, char *out, size_t cap, int merge, int input) {
    if (out)
        out[0] = 0;
    fflush(NULL);
    int pipefd[2], rc = 1;
#ifdef _WIN32
    int save0 = -1;
    int save1 = -1, save2 = -1;
    if (input >= 0) {
        save0 = _dup(0);
        if (save0 < 0 || _dup2(input, 0)) return 1;
    }
    if (out) {
        if (_pipe(pipefd, 8192, _O_BINARY | _O_NOINHERIT))
            return 1;
        save1 = _dup(1);
        save2 = _dup(2);
        _dup2(pipefd[1], 1);
        if (merge)
            _dup2(pipefd[1], 2);
    }
    int n = 0;
    while (v[n])
        n++;
    char **q = resize(NULL, (n + 1) * sizeof(*q));
    for (int i = 0; i < n; i++)
        q[i] = winarg(v[i]);
    q[n] = NULL;
    intptr_t pid = _spawnvp(_P_NOWAIT, v[0], (const char *const *)q);
    for (int i = 0; i < n; i++)
        free(q[i]);
    free(q);
    if (save0 >= 0) { _dup2(save0, 0); close(save0); }
    if (out) {
        _dup2(save1, 1);
        _dup2(save2, 2);
        close(save1);
        close(save2);
    }
#else
    if (out && pipe(pipefd))
        return 1;
    pid_t pid = fork();
    if (!pid) {
        signal(SIGINT, SIG_DFL);
        if (input >= 0 && dup2(input, 0) < 0)
            _exit(126);
        if (out) {
            close(pipefd[0]);
            if (dup2(pipefd[1], 1) < 0 || (merge && dup2(pipefd[1], 2) < 0))
                _exit(126);
            close(pipefd[1]);
        }
        execvp(v[0], v);
        perror(v[0]);
        _exit(127);
    }
#endif
    if (out) {
        close(pipefd[1]);
        size_t used = 0;
        int truncated = 0;
        char buf[4096];
        for (;;) {
            int got = read(pipefd[0], buf, sizeof buf);
            if (got < 0 && errno == EINTR)
                continue;
            if (got <= 0)
                break;
            size_t take = (size_t)got < cap - 1 - used ? (size_t)got : cap - 1 - used;
            if (take < (size_t)got)
                truncated = 1;
            memcpy(out + used, buf, take);
            used += take;
        }
        close(pipefd[0]);
        out[used] = 0;
        if (truncated) {
            const char note[] = "\n[Output truncated]\n";
            if (merge && cap >= sizeof note)
                memcpy(out + cap - sizeof note, note, sizeof note);
            else
                out[0] = 0;
        }
    }
    if (pid < 0)
        return 1;
#ifdef _WIN32
    return _cwait(&rc, pid, 0) < 0 ? 1 : rc;
#else
    while (waitpid(pid, &rc, 0) < 0)
        if (errno != EINTR)
            return 1;
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : 128 + WTERMSIG(rc);
#endif
}
static int run(char **v) { return child(v, NULL, 0, 0, -1); }
#ifdef __APPLE__
static int loaded(char *unit) {
    static char quiet[1 << 16];
    return !child(args("launchctl", "print", unit), quiet, sizeof quiet, 1, -1);
}
// bootout returns while the service is still stopping, and a start in that time is lost: wait for the
// end. launchd kills a service that takes longer than 20 s (ExitTimeOut).
static int unload(char *unit) {
    if (loaded(unit) && run(args("launchctl", "bootout", unit)))
        return 1;
    for (int i = 0; i < 250 && loaded(unit); i++) usleep(100000);
    return loaded(unit) ? error("the service did not stop") : 0;
}
#endif
static int foreground(char **v) {
#ifdef _WIN32
    return run(v);
#else
    signal(SIGPIPE, SIG_DFL);
    execvp(v[0], v);
    perror(v[0]);
    return 1;
#endif
}
static int mesh_command(int n, char **v) {
    char **a = resize(NULL, (n + 3) * sizeof *a);
    a[0] = self;
    a[1] = "mesh";
    memcpy(a + 2, v, n * sizeof *a);
    a[n + 2] = NULL;
#ifdef _WIN32
    // Status 75 asks for one restart in userspace. A parent does it once the child has cleaned up.
    if (n && eq(v[n > 2 && eq(*v, "--home") ? 2 : 0], "connect") && !getenv("XTRIM_MESH_CHILD")) {
        if (_putenv_s("XTRIM_MESH_CHILD", "1")) return 1;
        int rc = run(a);
        if (rc != 75 || getenv("AXIS_MESH_RECONNECT") || _putenv_s("AXIS_MESH_RECONNECT", "1")) return rc;
        return run(a);
    }
#else
    signal(SIGPIPE, SIG_DFL);
#endif
    return mesh_main(n + 2, a);
}
static int numeric(const char *s, unsigned max) {
    if (!*s || s[strspn(s, "0123456789")])
        return 0;
    errno = 0;
    unsigned long v = strtoul(s, NULL, 10);
    return !errno && v <= max;
}
static int endpoint(const char *s, char *host, char *service) {
    const char *p = strrchr(s, ':');
    if (!p || strlen(s) > 255 || !numeric(p + 1, 65535) || !atoi(p + 1))
        return 0;
    snprintf(service, 6, "%u", (unsigned)atoi(p + 1));
    if (*s == '[') {
        if (p - s < 3 || p[-1] != ']')
            return 0;
        s++;
        p--;
    } else if (memchr(s, ':', p - s))
        return 0;
    size_t n = p - s;
    if (!n || strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.:-") < n)
        return 0;
    memcpy(host, s, n);
    host[n] = 0;
    return 1;
}
#include "profile.h"
#include "status.h"
#include "terminal.h"
#ifndef SERVICE
#define SERVICE "/Library/LaunchDaemons/xtrim.plist"
#endif
#ifdef __APPLE__
#ifndef HOME
#define HOME "/Library/Xtrim"
#endif
#define PARKED HOME "/xtrim.plist"
static int reserve_ordinary(void);
static int resume_startup(void);
#endif
static int service(char *cmd, char *name) {
    if (!name_ok(name) || strlen(name) > 240)
        return bad();
    char unit[270];
    const char *verb = eq(cmd, "up") ? "start" : eq(cmd, "down") ? "stop" : cmd;
#ifdef _WIN32
    snprintf(unit, sizeof unit, eq(name, "xtrim") ? "%s" : "AxisTunnel$%s", name); // others: standalone engine tunnels
    if (eq(cmd, "logs") || eq(cmd, "restart")) {
        char script[512], log[260];
        snprintf(log, sizeof log, "AXIS\\%s", name);
        snprintf(script, sizeof script,
                 eq(cmd, "logs") ? "Get-Content -Tail 80 -LiteralPath (Join-Path $env:ProgramData "
                                   "'%s.log') -ErrorAction Stop"
                                 : "Restart-Service -Name '%s' -ErrorAction Stop",
                 eq(cmd, "logs") ? eq(name, "xtrim") ? "Xtrim\\xtrim" : log : unit);
        return run(args("powershell.exe", "-NoProfile", "-Command", script));
    }
    return run(args("sc.exe", (char *)verb, unit));
#else
    if (!strcasestr(name, "xtrim") && !strcasestr(name, "axis"))
        return bad();
#ifdef __APPLE__
    (void)verb;
    snprintf(unit, sizeof unit, "system/%s", name);
    if (eq(cmd, "logs"))
        return eq(name, "xtrim") ? run(args("tail", "-n", "80", "/var/log/xtrim.log"))
                                : run(args("/usr/bin/log", "show", "--last", "10m", "--predicate", "process == \"xtrim\""));
    if (eq(name, "xtrim")) { // launchd restarts a stopped service, so down unloads it until up or the next boot
        if (reserve_ordinary()) return 1;
        if (eq(cmd, "down"))
            return unload(unit);
        if (!loaded(unit))
            return resume_startup() || run(args("launchctl", "bootstrap", "system", SERVICE));
    }
    if (eq(cmd, "down"))
        return run(args("launchctl", "kill", "SIGTERM", unit));
    if (eq(cmd, "restart"))
        return run(args("launchctl", "kickstart", "-k", unit));
    return run(args("launchctl", "kickstart", unit));
#else
    if (eq(name, "xtrim") && !access("/etc/init.d/xtrim", X_OK))
        return eq(cmd, "logs") ? run(args("logread", "-e", "xtrim"))
                               : run(args("/etc/init.d/xtrim", (char *)verb));
    snprintf(unit, sizeof unit, "%s.service", name);
    if (eq(cmd, "logs"))
        return run(args("journalctl", "--no-pager", "-n", "80", "-u", unit));
    return run(args("systemctl", (char *)verb, unit));
#endif
#endif
}
// The one background service (D017): every system runs the same command, xtrim connect, from
// boot, restarts it when it stops and keeps its output in the system log. The name is "xtrim", so
// xtrim up|down|restart|logs manage it without an argument.
static int install_service(void) {
#ifdef _WIN32
    char bin[4200];
    snprintf(bin, sizeof bin, "\"%s\" /service", self);
    char quiet[4096]; // replace a previous definition; a missing one is not an error
    child(args("sc.exe", "stop", "xtrim"), quiet, sizeof quiet, 1, -1);
    child(args("sc.exe", "delete", "xtrim"), quiet, sizeof quiet, 1, -1);
    return run(args("sc.exe", "create", "xtrim", "binPath=", bin, "start=", "auto", "DisplayName=", "Xtrim")) ||
           run(args("sc.exe", "failure", "xtrim", "reset=", "60", "actions=", "restart/1000/restart/2000/restart/5000")) ||
           run(args("sc.exe", "failureflag", "xtrim", "1")) || run(args("sc.exe", "start", "xtrim"));
#else
    if (strpbrk(self, "\"\\<>& \n"))
        return error("install Xtrim in a path without spaces or quotes");
    char text[sizeof self + 1024]; // the definition around the program path
#ifdef __APPLE__
    const char *file = SERVICE;
    snprintf(text, sizeof text,
             "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
             "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
             "<plist version=\"1.0\"><dict>\n<key>Label</key><string>xtrim</string>\n"
             "<key>ProgramArguments</key><array><string>%s</string><string>connect</string></array>\n"
             "<key>RunAtLoad</key><true/>\n<key>KeepAlive</key><true/>\n"
             "<key>StandardOutPath</key><string>/var/log/xtrim.log</string>\n"
             "<key>StandardErrorPath</key><string>/var/log/xtrim.log</string>\n</dict></plist>\n", self);
#else
    if (!access("/etc/init.d/xtrim", X_OK)) // OpenWrt: the package's procd service
        return run(args("/etc/init.d/xtrim", "enable")) || run(args("/etc/init.d/xtrim", "restart"));
    const char *file = "/etc/systemd/system/xtrim.service";
    snprintf(text, sizeof text,
             "[Unit]\nDescription=Xtrim\nWants=network-online.target\nAfter=network-online.target\n\n"
             "[Service]\nExecStart=%s connect\nRestart=always\nRestartSec=5\n\n"
             "[Install]\nWantedBy=multi-user.target\n", self);
#endif
    FILE *f = fopen(file, "w");
    if (!f || fputs(text, f) < 0 || fclose(f) || chmod(file, 0644))
        return error("cannot write the service definition");
#ifdef __APPLE__
    return unload("system/xtrim") || run(args("launchctl", "bootstrap", "system", (char *)file));
#else
    return run(args("systemctl", "daemon-reload")) || run(args("systemctl", "enable", "xtrim.service")) ||
           run(args("systemctl", "restart", "xtrim.service"));
#endif
#endif
}
// xtrim create | invite [SECONDS] | join: the one way to form a network (D017)
static int onboard(int n, char **v) {
#if !defined(_WIN32) && !defined(__APPLE__)
    if (geteuid())
        return error("run as root, for example with sudo");
#endif
    if (eq(*v, "invite")) {
        // A ticket is single-use and the inviter answers it while waiting: ten minutes for one person
        // to pass a line along. Choose another lifetime in seconds.
        char *life = n == 2 ? v[1] : "600";
        return n > 2 || !numeric(life, INT_MAX) || !atoi(life) ? bad() : run(args(self, "mesh", "invite", life));
    }
    if (n != 1)
        return bad();
    int rc = run(args(self, "mesh", eq(*v, "create") ? "create" : "accept"));
    if (rc)
        return rc;
    if (install_service())
        return error("enrolled, but the background service did not start; run xtrim up");
    puts("Xtrim now runs in the background and starts at boot: xtrim status shows it, xtrim down stops it.");
    return 0;
}
#include "control.h"
static int cli(int n, char **v) {
#ifdef _WIN32
    if (n == 1 && eq(*v, "state")) return state();
#endif
#ifdef __APPLE__
    if (n == 1 && eq(*v, "control"))
        return control();
    if (n == 1 && eq(*v, "install"))
        return install_control();
#endif
#ifdef __linux__
    if (n > 1 && eq(*v, "mesh") && eq(v[1], "gateway")) { v++; n--; }
    if (n && eq(*v, "gateway")) {
        v[0] = "/usr/lib/xtrim/gateway";
        return access(*v, X_OK) ? error("gateway integration is not installed") : foreground(v);
    }
#endif
    if (n && (eq(*v, "mesh") || eq(*v, "connect") || eq(*v, "peers") || eq(*v, "exit") || eq(*v, "create") ||
              eq(*v, "invite") || eq(*v, "join"))) {
#ifdef __APPLE__
        if (!eq(*v, "mesh") && geteuid()) {
            v[-1] = self;
            char **a = resize(NULL, (n + 3) * sizeof *a);
            a[0] = "/usr/bin/sudo";
            memcpy(a + 1, v - 1, (n + 2) * sizeof *a);
            return foreground(a);
        }
        // Lock before writes. Service-only commands lock in service(), after flag parsing.
        if ((eq(*v, "exit") || eq(*v, "create") || eq(*v, "join")) && reserve_ordinary()) return 1;
#endif
        if (eq(*v, "create") || eq(*v, "invite") || eq(*v, "join"))
            return onboard(n, v);
        // This device's exit: a signed exit member, or off. The background service applies it.
        if (eq(*v, "exit"))
            return n != 2 ? bad() : run(args(self, "mesh", "exit", v[1])) || service("restart", "xtrim");
        if (eq(*v, "mesh")) {
            v++;
            n--;
        }
        return mesh_command(n, v);
    }
    int json = 0, color = !getenv("NO_COLOR"), k = 0;
    for (int i = 0; i < n; i++)
        if (eq(v[i], "--json"))
            json = 1;
        else if (eq(v[i], "--no-color"))
            color = 0;
        else
            v[k++] = v[i];
    n = k;
    v[n] = NULL;
    if (!n && !json && isatty(0) && isatty(1))
        return dashboard("", color);
    char *cmd = n ? *v : "status", *key = NULL;
    if (n) {
        n--;
        v++;
    }
    if (eq(cmd, "peer") && n) {
        if (eq(*v, "list")) {
            cmd = "status";
            n--;
            v++;
        } else if (eq(*v, "show") && n >= 2 && *v[1]) {
            cmd = "show";
            key = v[1];
            n -= 2;
            v += 2;
        }
    }
    if (eq(cmd, "status") && n && eq(v[n - 1], "--verbose")) {
        cmd = "show";
        n--;
    }
    if (eq(cmd, "status") && n && eq(v[0], "--verbose")) {
        cmd = "show";
        n--;
        v++;
    }
    if (eq(cmd, "status") || eq(cmd, "show") || eq(cmd, "paths") || eq(cmd, "doctor") || eq(cmd, "ip") ||
        (!json && (eq(cmd, "watch") || eq(cmd, "netcheck") || eq(cmd, "tui")))) {
        if (n > 1 || (n && !name_ok(*v)))
            return bad();
        char *name = n ? *v : "";
        return eq(cmd, "tui") ? dashboard(name, color) : report(cmd, name, key, json);
    }
    if (json)
        return bad();
    if (eq(cmd, "help") || eq(cmd, "-h") || eq(cmd, "--help")) {
        puts(help);
        return 0;
    }
    if (eq(cmd, "version") || eq(cmd, "--version")) {
        printf("Xtrim %s (%s/%s), AXIS %s\n", VERSION, PLATFORM, CPU, AXIS_VERSION);
        return 0;
    }
    if (eq(cmd, "ping") && n == 1) {
        unsigned char buf[16];
        int six = inet_pton(AF_INET6, *v, buf) == 1;
        if (!six && inet_pton(AF_INET, *v, buf) != 1)
            return bad();
#ifdef _WIN32
        return run(args("ping", "-n", "3", *v));
#else
        return run(args(six && eq(PLATFORM, "darwin") ? "ping6" : "ping", "-c", "3", *v));
#endif
    }
    if (eq(cmd, "up") && n == 2 && eq(*v, "-f")) {
        if (run(args(self, "axis", "check", v[1])))
            return error("use a paired profile");
        return foreground(args(self, "axis", "-f", v[1]));
    }
    if (eq(cmd, "up") || eq(cmd, "down") || eq(cmd, "logs") || eq(cmd, "restart"))
        return n > 1 ? bad() : service(cmd, n ? *v : "xtrim");
    return profile(cmd, n, v);
}
int main(int argc, char **argv) {
#ifdef _WIN32
    WSADATA w;
    if (WSAStartup(MAKEWORD(2, 2), &w))
        return 1;
#else
    umask(077);
    signal(SIGPIPE, SIG_IGN);
#endif
    if (paths_init())
        return error("cannot locate client");
#ifdef _WIN32
    if (argc == 2 && eq(argv[1], "/service")) // started by the service manager: connect (D017)
        return mesh_main(argc, argv);
    if (argc > 1 && *argv[1] == '/') // the engine's own service commands
        return axis_main(argc, argv);
#endif
    if (argc > 1 && eq(argv[1], "axis")) {
#ifndef _WIN32
        signal(SIGPIPE, SIG_DFL);
#endif
        argv[1] = "axis";
        return axis_main(argc - 1, argv + 1);
    }
    return cli(argc - 1, argv + 1);
}
