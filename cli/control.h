// The app's way in. The app runs as an ordinary user and the engine as root, so launchd listens on
// SOCKET and starts "xtrim control" for each connection, with the connection as stdin and stdout.
// docs/control-api.md is the contract. Raise API only for a change that breaks existing clients.
// A request is two lines, a command and its secret (a passphrase, a ticket or nothing). The reply is
// the command's own output and a last line "exit N". Hanging up stops the command.
#ifdef __APPLE__
#include <grp.h>
#include <poll.h>
#include <pwd.h>
#define SOCKET "/var/run/xtrim.sock"
#define HOME "/Library/Xtrim"
#define API 1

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
static int state(void) {
    static char members[1 << 20], quiet[1 << 16];
    int null = open("/dev/null", O_WRONLY); // the reply is the object alone, without diagnostics
    if (null >= 0)
        dup2(null, 2);
    int member = !child(args(self, "mesh", "peers", "--json"), members, sizeof members, 0, -1);
    int running = !child(args("launchctl", "print", "system/xtrim"), quiet, sizeof quiet, 1, -1);
    printf("{\"api\":%d,\"version\":\"%s\",\"running\":%s,\"network\":%s,\"tunnels\":", API, VERSION, running ? "true" : "false",
           member ? trim(members) : "null");
    report("status", "", NULL, 1);
    puts("}");
    return 0;
}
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
    char *v[4] = {self}, *next;
    int whole = request_line(line, sizeof line) && request_line(secret, sizeof secret), n = 1, rc;
    for (char *s = strtok_r(line, " ", &next); s && n < 3; s = strtok_r(NULL, " ", &next))
        v[n++] = s;
    static const char *const plain[] = {"create", "join", "invite", "up", "down"}, *const named[] = {"exit", "revoke"};
    int allowed = n == 2 && eq(v[1], "state");
    for (int i = 0; i < 5; i++) allowed |= n == 2 && eq(v[1], plain[i]);
    for (int i = 0; i < 2; i++) allowed |= n == 3 && eq(v[1], named[i]) && *v[2] != '-';
    if (!administrator()) // a refusal is a reply like any other
        rc = error("use an administrator account");
    else if (!whole)
        rc = bad();
    else if (!allowed)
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
    child(args("launchctl", "bootout", "system/xtrim.control"), quiet, sizeof quiet, 1, -1);
    if (run(args("launchctl", "bootstrap", "system", (char *)file)))
        return error("cannot start the app's service");
    // An update also moves the running network to the new program.
    return access(SERVICE, F_OK) || child(args("launchctl", "print", "system/xtrim"), quiet, sizeof quiet, 1, -1)
               ? 0 : service("restart", "xtrim");
}
#endif
