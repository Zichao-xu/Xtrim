// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// The app's way in. The app runs as an ordinary user and the engine as root, so launchd listens on
// SOCKET and starts "xtrim control" for each connection, with the connection as stdin and stdout.
// docs/control-api.md is the contract. Raise API only for a change that breaks existing clients.
// A request is two lines, a command and its secret (a passphrase, a ticket or nothing). The reply is
// the command's own output and a last line "exit N". Hanging up stops the command.
#define API 1
#ifdef __APPLE__
#include <grp.h>
#include <poll.h>
#include <pwd.h>
#include <sys/kern_control.h>
#include <sys/sys_domain.h>
#define SOCKET "/var/run/xtrim.sock"
#ifndef CONTROL_LOCK
#define CONTROL_LOCK "/var/run/xtrim.control.lock"
#endif
#ifndef KERNEL_CONTROL
#define KERNEL_CONTROL "org.axis.kif"
#endif

// Byte 0 covers a managed connection, byte 1 a change to the saved exit.
// A normal service transition needs both. The native Mesh home lock still
// admits exactly one engine. The kernel releases both locks on process exit.
enum operation { ORDINARY, SESSION, SELECT_EXIT };
static int reserve_control(enum operation op) {
    int fd = open(CONTROL_LOCK, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    struct flock lk = {.l_type = F_WRLCK, .l_whence = SEEK_SET,
                       .l_start = op == SELECT_EXIT, .l_len = op != ORDINARY};
    if (fd < 0) return 0;
    if (!fcntl(fd, F_SETLK, &lk)) return 1; // one CLI action per process
    close(fd);
    return 0;
}
static int session_active(void) {
    int fd = open(CONTROL_LOCK, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    struct flock lk = {.l_type = F_WRLCK, .l_whence = SEEK_SET, .l_len = 1};
    int active = fcntl(fd, F_GETLK, &lk) ? -1 : lk.l_type == F_WRLCK && lk.l_len == 1;
    close(fd);
    return active;
}
static int reserve_ordinary(void) {
    return reserve_control(ORDINARY) ? 0 : error("another Xtrim operation owns this network");
}

// Only the ordinary service should start at boot. Preserve a stopped job
// outside LaunchDaemons until the next explicit ordinary up or restart.
// Return 1 for a move, 0 for no job and -1 for a conflict or I/O error.
static int move_startup(const char *from, const char *to) {
    struct stat st;
    if (lstat(from, &st)) return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(st.st_mode) || renamex_np(from, to, RENAME_EXCL)) return -1;
    return 1;
}
static int resume_startup(void) { return move_startup(PARKED, SERVICE) < 0; }

static int session_socket = -1, session_result = 1;
static void finish_session(void) {
    // Registered before Mesh, so its DNS, routes and engine are gone first.
    dprintf(session_socket, "exit %d\n", session_result);
}
static int kernel_loaded(void) {
    int fd = socket(PF_SYSTEM, SOCK_DGRAM, SYSPROTO_CONTROL);
    if (fd < 0) return 0;
    struct ctl_info info = {.ctl_name = KERNEL_CONTROL};
    int ok = !ioctl(fd, CTLIOCGINFO, &info) && info.ctl_id;
    close(fd);
    return ok;
}
static int load_kernel(void) {
    return kernel_loaded() ||
           (!run(args("/usr/bin/kmutil", "load", "-p", "/Library/Extensions/axis.kext")) && kernel_loaded());
}
// The controller's firewall has to tell the sockets of this session from those of other root
// processes, and hole punching opens them on any port. Its rule can match the user and group that
// opened a socket, so a session takes this group before its first one.
#define SESSION_GROUP ((gid_t)-2)
static int mesh_session_ready(int fd, const char *device) {
    int moved = move_startup(SERVICE, PARKED);
    if (moved < 0) return 1;
    if (dprintf(fd, "ready %s\n", device) >= 0) return 0;
    if (moved) resume_startup();
    return 1;
}
static int member_id(const char *s) {
    return strlen(s) == 64 && hexstr(s) && strspn(s, "0") != 64;
}
static int managed_request(int n, char **v) {
    return n == 4 && (eq(v[1], "session") || eq(v[1], "select")) &&
           member_id(v[2]) && (eq(v[3], "off") || member_id(v[3]));
}
static int managed(char **v) {
    int live = eq(v[1], "session");
    if (!reserve_control(live ? SESSION : SELECT_EXIT) || loaded("system/xtrim")) return 2;
    // Keep the socket out of the engine and its helpers. A normal return,
    // a failure in Mesh and client cancellation all unwind through exit().
    session_socket = fcntl(0, F_DUPFD_CLOEXEC, 3);
    int null = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (session_socket < 0 || null < 0 || atexit(finish_session)) return 1;
    signal(SIGPIPE, SIG_IGN);
    for (int i = 0; i <= 2; i++)
        if (dup2(null, i) < 0) exit(1);
    if (null > 2) close(null);
    if (live && !load_kernel()) exit(session_result = 3);
    if (live && setgid(SESSION_GROUP)) exit(1);
    const MeshHost host = {session_socket, mesh_session_ready};
    session_result = mesh_control(self, live ? &host : NULL, v[2], v[3]);
    exit(session_result);
}

// Administrators may already become root; nobody else may use the socket.
static int administrator(void) {
    uid_t uid;
    gid_t gid;
    int groups[64], n = 64;
    if (getpeereid(0, &uid, &gid))
        return 0;
    struct passwd *user = getpwuid(uid);
    if (!uid || !user)
        return !uid;
    getgrouplist(user->pw_name, user->pw_gid, groups, &n);
    for (int i = 0; i < n && i < 64; i++)
        if (groups[i] == 80) // admin
            return 1;
    return 0;
}
static int request_line(char *s, size_t cap) {
    size_t n = 0;
    while (n < cap - 1 && read(0, s + n, 1) == 1)
        if (s[n++] == '\n') {
            s[n - 1] = 0;
            return 1;
        }
    return 0;
}
#endif
#if defined(__APPLE__) || defined(_WIN32)
static int state_reply(const Snapshot *s, const char *network, int running, int active) {
    // Unknown ownership or failed discovery cannot be presented as idle.
    if (!s || !*network || active < 0)
        return 1;
    printf("{\"api\":%d,\"version\":\"%s\",\"mesh_session\":1,\"session_active\":%s,"
           "\"running\":%s,\"network\":%s,\"tunnels\":", API, VERSION, active ? "true" : "false",
           running ? "true" : "false", network);
    json_tunnels(s, NULL); // API 1 reports individual failures in tunnels[].error.
    puts("}");
    return ferror(stdout) != 0;
}
#ifdef _WIN32
static int windows_running(void) {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return -1;
    SC_HANDLE unit = OpenServiceW(scm, L"xtrim", SERVICE_QUERY_STATUS);
    SERVICE_STATUS status;
    int result = !unit ? (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST ? 0 : -1)
                       : QueryServiceStatus(unit, &status) ? status.dwCurrentState != SERVICE_STOPPED : -1;
    if (unit) CloseServiceHandle(unit);
    CloseServiceHandle(scm);
    return result;
}
#endif
static int state(void) {
    static char members[1 << 20];
#ifdef _WIN32
    int running = windows_running(), active = 0;
    if (running < 0) return 1;
    int null = open("NUL", O_WRONLY);
#else
    int running = loaded("system/xtrim"), active = session_active();
    int null = open("/dev/null", O_WRONLY);
#endif // the reply is the object alone, without diagnostics
    if (null >= 0)
        dup2(null, 2);
    int member = !child(args(self, "mesh", "peers", "--json"), members, sizeof members, 0, -1);
    Snapshot s = {0};
    int rc = state_reply(snapshot(&s, "") ? NULL : &s, member ? trim(members) : "null", running, active);
    release_snapshot(&s);
    return rc;
}
#endif
#ifdef __APPLE__
static int relay(char **v, const char *secret) {
    int in[2], rc;
    if (pipe(in) || fcntl(in[1], F_SETFD, FD_CLOEXEC))
        return 1;
    fflush(NULL);
    pid_t pid = fork();
    if (!pid) {
        setpgid(0, 0);
        dup2(in[0], 0);
        dup2(1, 2);
        close(in[0]);
        execv(self, v);
        _exit(127);
    }
    close(in[0]);
    signal(SIGPIPE, SIG_IGN);
    dprintf(in[1], "%s\n", secret);
    close(in[1]);
    while (pid > 0 && !waitpid(pid, &rc, WNOHANG)) {
        char c;
        struct pollfd p = {0, POLLIN, 0};
        if (poll(&p, 1, 100) > 0 && read(0, &c, 1) <= 0) {
            kill(-pid, SIGTERM);
            waitpid(pid, &rc, 0);
            break;
        }
    }
    return pid > 0 && WIFEXITED(rc) ? WEXITSTATUS(rc) : 1;
}
static int control(void) {
    static char line[256], secret[4096];
    char *v[6] = {self}, *next;
    int whole = request_line(line, sizeof line) && request_line(secret, sizeof secret), n = 1, rc;
    for (char *s = strtok_r(line, " ", &next); s && n < 5; s = strtok_r(NULL, " ", &next))
        v[n++] = s;
    static const char *const plain[] = {"create", "join", "invite", "up", "down"}, *const named[] = {"exit", "revoke"};
    int allowed = n == 2 && eq(v[1], "state");
    for (int i = 0; i < 5; i++) allowed |= n == 2 && eq(v[1], plain[i]);
    for (int i = 0; i < 2; i++) allowed |= n == 3 && eq(v[1], named[i]) && *v[2] != '-';
    if (!administrator()) // a refusal is a reply like any other
        rc = error("use an administrator account");
    else if (!whole)
        rc = bad();
    else if (managed_request(n, v) && !*secret) {
        uid_t uid;
        gid_t gid;
        rc = !getpeereid(0, &uid, &gid) && !uid ? managed(v) : 1;
    } else if (!allowed)
        rc = error("unsupported request");
    else if (eq(v[1], "state"))
        rc = state();
    else if (eq(v[1], "revoke"))
        rc = relay(args(self, "mesh", "revoke", v[2]), secret);
    else
        rc = relay(v, secret);
    printf("exit %d\n", rc);
    fflush(NULL);
    return 0;
}
// Copy the program where only root can change it and let launchd listen for the app.
static int install_control(void) {
    if (geteuid())
        return error("run as root, for example with sudo");
    if (reserve_ordinary()) return 1;
    const char *file = "/Library/LaunchDaemons/xtrim.control.plist";
    char quiet[4096];
    if (mkdir(HOME, 0755) && errno != EEXIST)
        return error("cannot create " HOME);
    struct stat st;
    if (lstat(HOME, &st) || !S_ISDIR(st.st_mode) || st.st_uid || st.st_mode & 022 ||
        chmod(HOME, 0755)) // everyone may run it, whatever the caller's umask
        return error(HOME " must belong to root only");
    // Several apps may bring this program. An older one must not replace a newer one.
    char *const installed[] = {HOME "/xtrim", "version", NULL};
    if (!access(*installed, X_OK) && !child((char **)installed, quiet, sizeof quiet, 0, -1) &&
        !strncmp(quiet, "Xtrim ", 6) && atoi(VERSION) && atoi(quiet + 6) > atoi(VERSION))
        return error("a newer Xtrim is already installed in " HOME);
    // rename keeps a running program intact
    if (run(args("/usr/bin/install", "-o", "root", "-g", "wheel", "-m", "755", self, HOME "/xtrim.new")) ||
        rename(HOME "/xtrim.new", HOME "/xtrim"))
        return error("cannot install the program");
    FILE *f = fopen(file, "w");
    if (!f || fputs("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                    "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                    "<plist version=\"1.0\"><dict>\n<key>Label</key><string>xtrim.control</string>\n"
                    "<key>ProgramArguments</key><array><string>" HOME "/xtrim</string><string>control</string></array>\n"
                    "<key>inetdCompatibility</key><dict><key>Wait</key><false/></dict>\n"
                    "<key>Sockets</key><dict><key>Listeners</key><dict><key>SockPathName</key><string>" SOCKET "</string>"
                    "<key>SockPathMode</key><integer>438</integer></dict></dict>\n</dict></plist>\n", f) < 0 ||
        fclose(f) || chmod(file, 0644))
        return error("cannot write the service definition");
    if (unload("system/xtrim.control") || run(args("launchctl", "bootstrap", "system", (char *)file)))
        return error("cannot start the app's service");
    // An update also moves the running network to the new program.
    return access(SERVICE, F_OK) || !loaded("system/xtrim") ? 0 : service("restart", "xtrim");
}
#endif
