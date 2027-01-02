// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Exercise production parsing without a privileged local status socket.
#define TUNNELS "tunnels"
#ifdef __APPLE__
#define CONTROL_LOCK "control.lock"
#define HOME "."
#define SERVICE "startup.plist"
#define KERNEL_CONTROL "com.apple.net.utun_control" // always there
#include <unistd.h>
static int record_group(gid_t);
#define setgid record_group
#endif
#define main axis_entry
#include "main.c"
#undef main
int axis_main(int argc, char **argv) { return !argc || !argv; }
int mesh_main(int argc, char **argv) { return !argc || !argv; } // both have their own tests
#include <assert.h>
#define KEY "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define END "errno=0\n\n"
#define PORT "listen_port=42100\n"
#define LOCAL "local_public_key=" KEY "\n"
#define PEER "public_key=" KEY "\n"
#define OTHER "public_key=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n"

static int reply_ok(const char *s) {
    Tunnel t = {.raw = copy(s)};
    int ok = parse(&t);
    clear_peers(&t);
    free(t.raw);
    return ok;
}
#ifdef __APPLE__
static gid_t identity;
static int record_group(gid_t group) { identity = group; return 0; }
// Never start a network in this test. Only a live session may have left its group by now.
int mesh_control(char *program, const MeshHost *host, const char *network, const char *choice) {
    (void)program;
    (void)network;
    (void)choice;
    return identity != (host ? SESSION_GROUP : 0);
}
static void test_requests(void) {
    char upper[] = KEY, zero[] = KEY;
    upper[0] = 'A';
    memset(zero, '0', 64);
    char *bad[] = {"", "192.0.2.2", KEY "a", &KEY[1], upper, zero};
    for (int i = 0; i < 2; i++) {
        char *cmd = i ? "session" : "select";
        assert(managed_request(4, args(self, cmd, KEY, "off")));
        assert(managed_request(4, args(self, cmd, KEY, KEY)));
        assert(!managed_request(3, args(self, cmd, KEY)));
        assert(!managed_request(5, args(self, cmd, KEY, KEY, "extra")));
        for (size_t j = 0; j < lenof(bad); j++) {
            assert(!managed_request(4, args(self, cmd, bad[j], "off")));
            assert(!managed_request(4, args(self, cmd, KEY, bad[j])));
        }
    }
    assert(!managed_request(4, args(self, "up", KEY, "off")));
}

static void wait_ok(pid_t child) {
    int status;
    assert(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
}
// POSIX record locks belong to a process. Observe and contend from separate
// clients, then verify that exiting the holder releases its reservation.
static void test_reservations(void) {
    enum operation ops[] = {SESSION, SELECT_EXIT, ORDINARY};
    for (size_t i = 0; i < lenof(ops); i++) {
        pid_t holder = fork();
        if (!holder) {
            assert(reserve_control(ops[i]));
            for (size_t j = 0; j < lenof(ops); j++) {
                pid_t other = fork();
                if (!other) {
                    assert(session_active() == (ops[i] == SESSION));
                    assert(reserve_control(ops[j]) == (i != j && ops[i] != ORDINARY && ops[j] != ORDINARY));
                    _exit(0);
                }
                wait_ok(other);
            }
            _exit(0);
        }
        wait_ok(holder);
        assert(session_active() == 0);
    }
    assert(!unlink(CONTROL_LOCK));
}

static void test_identity(void) {
    if (loaded("system/xtrim")) return; // its owner refuses a session
    for (int i = 0; i < 2; i++) {
        int pair[2];
        assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
        pid_t session = fork();
        if (!session) {
            assert(dup2(pair[1], 0) == 0 && !close(pair[0]) && !close(pair[1]));
            _exit(managed(args(self, i ? "session" : "select", KEY, "off")));
        }
        assert(!close(pair[1]));
        char reply[32] = "";
        assert(read(pair[0], reply, sizeof reply - 1) > 0 && eq(reply, "exit 0\n"));
        wait_ok(session);
        assert(!close(pair[0]));
    }
    assert(!unlink(CONTROL_LOCK));
}

static void test_startup(void) {
    FILE *reply = tmpfile();
    int job = open(SERVICE, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(reply && job >= 0 && write(job, "x", 1) == 1 && !close(job));
    assert(mesh_session_ready(-1, "axis0") && !access(SERVICE, F_OK) && access(PARKED, F_OK));
    assert(!mesh_session_ready(fileno(reply), "axis0"));
    assert(mesh_session_ready(-1, "axis0") && access(SERVICE, F_OK) && !access(PARKED, F_OK));
    rewind(reply);
    char line[32];
    assert(fgets(line, sizeof line, reply) && eq(line, "ready axis0\n"));
    assert(access(SERVICE, F_OK) && !access(PARKED, F_OK));
    assert(!resume_startup() && access(PARKED, F_OK));
    job = open(PARKED, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(job >= 0 && !close(job));
    assert(mesh_session_ready(fileno(reply), "axis0") && resume_startup());
    struct stat st;
    assert(!stat(SERVICE, &st) && st.st_size == 1 && !stat(PARKED, &st) && st.st_size == 0);
    assert(!unlink(PARKED) && !unlink(SERVICE) && !resume_startup());
    fclose(reply);
}

static void test_state_reply(void) {
    FILE *out = tmpfile();
    int saved = dup(STDOUT_FILENO);
    assert(out && saved >= 0 && dup2(fileno(out), STDOUT_FILENO) >= 0);
    assert(state_reply(NULL, "null", 0, 0) && !fflush(stdout) && ftell(out) == 0);
    Tunnel tunnels[] = {{.name = "axis0"}, {.name = "axis1", .err = "unavailable"}};
    Snapshot s = {.items = tunnels, .n = 2};
    assert(state_reply(&s, "null", 0, -1) && !fflush(stdout) && ftell(out) == 0);
    assert(!state_reply(&(Snapshot){0}, "null", 1, 0));
    assert(!state_reply(&s, "null", 0, 1) && !fflush(stdout));
    assert(dup2(saved, STDOUT_FILENO) >= 0);
    close(saved);
    rewind(out);
    char reply[1024] = {0};
    assert(fread(reply, 1, sizeof reply, out) < sizeof reply && feof(out));
    fclose(out);
    assert(strstr(reply, "\"mesh_session\":1,\"session_active\":false,\"running\":true") &&
           strstr(reply, "\"mesh_session\":1,\"session_active\":true") &&
           strstr(reply, "\"running\":false,\"network\":null,\"tunnels\":[{\"interface\":\"axis0\"") &&
           strstr(reply, "{\"interface\":\"axis1\"") && strstr(reply, "\"error\":\"unavailable\"}]\n}\n"));
}
#endif
static int serve(const char *name) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    snprintf(a.sun_path, sizeof a.sun_path, TUNNELS "/%s.sock", name);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(fd >= 0 && !bind(fd, (void *)&a, sizeof a) && !listen(fd, 1));
    return fd;
}
// An engine that was killed leaves its socket. Without the interface there is no tunnel, and
// reporting one would make a controller refuse to connect until the next reboot. Everything
// else that does not answer is still unknown.
static void test_ended_engine(void) {
#ifdef __APPLE__
    const char *present = "lo0";
#else
    const char *present = "lo";
#endif
    assert(!mkdir(TUNNELS, 0700) && !close(serve("gone0")));
    Snapshot s = {0};
    assert(!snapshot(&s, "") && !s.n);
    release_snapshot(&s);
    assert(!snapshot(&s, "gone0") && s.n == 1 && s.items[0].err); // asked for by name
    release_snapshot(&s);

    assert(!close(serve(present)) && !close(serve("gone1")) && !close(serve("secret")));
    assert(!chmod(TUNNELS "/secret.sock", 0));
    int live = serve("live"), status;
    pid_t engine = fork();
    if (!engine) {
        char request[7];
        const char reply[] = PORT END;
        int c = accept(live, NULL, NULL);
        _exit(c < 0 || read(c, request, 7) != 7 || write(c, reply, sizeof reply - 1) != sizeof reply - 1);
    }
    assert(engine > 0 && !close(live) && !snapshot(&s, ""));
    int secret = geteuid() != 0; // root may connect, and is refused
    assert(s.n == 2 + secret);
    assert(eq(s.items[0].name, "live") && !s.items[0].err && s.items[0].port == 42100);
    assert(eq(s.items[1].name, present) && s.items[1].err);
    assert(!secret || (eq(s.items[2].name, "secret") && s.items[2].err));
    release_snapshot(&s);
    assert(waitpid(engine, &status, 0) == engine && !status);
    const char *names[] = {"gone0", "gone1", "secret", "live", present};
    for (size_t i = 0; i < lenof(names); i++) {
        char path[64];
        snprintf(path, sizeof path, TUNNELS "/%s.sock", names[i]);
        assert(!unlink(path)); // reading a state changes nothing
    }
    assert(!rmdir(TUNNELS));
}
int main(void) {
    int cwd = open(".", O_RDONLY);
    char dir[] = "/tmp/xtrim-control-XXXXXX";
    assert(cwd >= 0 && mkdtemp(dir) && !chdir(dir));
    test_ended_engine();
#ifdef __APPLE__
    test_requests();
    test_reservations();
    test_identity();
    test_startup();
    test_state_reply();
#endif
    assert(!fchdir(cwd) && !close(cwd) && !rmdir(dir));
    Tunnel t = {.raw =
                    copy(PORT LOCAL PEER "protocol_version=246\n"
                         "allowed_ip=192.0.2.1/32\nallowed_ip=2001:db8::/64\nrx_bytes=1024\ntx_bytes=512\n"
                         "path_endpoint=[::1]:1\npath_state=up\npath_rtt_usec=1210\n"
                         "path_endpoint=127.0.0.1:1\npath_state=down\n" OTHER "protocol_version=247\n" END)};
    assert(parse(&t) && t.np == 2 && t.port == 42100);
    Peer *p = t.peers;
    assert(p->na == 2 && p->np == 2 && p->rx == 1024 && p->tx == 512 && p->paths[0].rtt == 1210 &&
           p[1].rx == 0 && p->proto == 246 && p[1].proto == 247);
    clear_peers(&t);
    free(t.raw);
    assert(reply_ok(PORT LOCAL END) && reply_ok(PORT PEER END));
    const char *bad_replies[] = {PORT "errno=0\n",
                                 PORT PEER OTHER PEER END,
                                 PORT PEER "protocol_version=246\nprotocol_version=247\n" END,
                                 PORT PEER "protocol_version=0\nprotocol_version=0\n" END,
                                 PORT "errno=1\n\n",
                                 PORT PEER "path_state=up\n" END,
                                 PORT PEER "rx_bytes=-1\n" END,
                                 PORT PEER "tx_bytes=18446744073709551616\n" END,
                                 PORT PEER "endpoint=\033[2J\n" END,
                                 LOCAL PORT END,
                                 PORT LOCAL LOCAL END,
                                 PORT PEER LOCAL END,
                                 PORT "local_public_key=x\n" END,
                                 PORT PORT END,
                                 PORT "public_key=x\n" END};
    for (size_t i = 0; i < lenof(bad_replies); i++)
        assert(!reply_ok(bad_replies[i]));
    assert(!name_ok("../bad") && !name_ok("-option") && name_ok("axis.0"));
    Prefix a, b;
    assert(prefix("192.0.2.9/24", &a) && prefix("192.0.2.0/24", &b) && !memcmp(&a, &b, sizeof a));
    assert(!prefix("192.0.2.1/33", &a) && !prefix("::1/128\n", &a));
    char h[256], s[6], hex[65];
    assert(endpoint("[::1]:65535", h, s) && eq(h, "::1") && eq(s, "65535"));
    assert(!endpoint("x:0", h, s) && !endpoint("host:1\n", h, s) && !endpoint("x:65536", h, s));
    assert(pubhex("qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqo=", hex) && eq(hex, KEY));
    assert(!pubhex("bad", hex));
    int connections = 0;
    for (size_t i = 0; i < lenof(menu); i++) {
        const Action *m = menu + i;
        if (eq(m->command, "mesh peers")) {
            assert(!m->fields[0] && eq(m->flags, "J"));
            connections++;
        }
        for (size_t j = 0; j < i; j++)
            assert(menu[j].key != m->key && !eq(menu[j].command, m->command));
        if (strchr("uxrfa zeIgGPNHSLB", m->key))
            assert(strchr(m->flags, '!'));
    }
    assert(connections == 1);
    puts("Client parser, profiles and menu checks passed");
}
