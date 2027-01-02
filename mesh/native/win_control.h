// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#include <iphlpapi.h>
#include <process.h>
#include <netioapi.h>
#include "win_dns.h"
static NET_LUID adapter;
static HANDLE dns_guard;
static void protect_dns(const char *ip) {
    struct in_addr dst;
    CHECK(inet_pton(AF_INET, ip, &dst)==1, "invalid DNS destination");
    DWORD rc=dns_guard_open(&dns_guard,adapter.Value,ntohl(dst.s_addr),NULL);
    if (rc) fprintf(stderr,"Xtrim DNS guard failed: 0x%08lx\n",rc);
    CHECK(!rc,"cannot constrain DNS to the selected exit");
}
static HANDLE engine, engine_input;
static MIB_UNICASTIPADDRESS_ROW added_address;
static MIB_IPFORWARD_ROW2 installed_routes[3*SLOTS + 2];
static size_t route_count;
static BOOL WINAPI mesh_ctrl(DWORD type) {
    stopping = 1;
    return TRUE;
}
// The background service (D017): the service manager's stop ends the run as Ctrl+C does, and the
// output goes to %ProgramData%\Xtrim\xtrim.log.
static SERVICE_STATUS_HANDLE service_handle;
static int (*service_body)(void);
static void service_state(DWORD state, DWORD code) {
    SERVICE_STATUS s = {SERVICE_WIN32_OWN_PROCESS, state, state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0, code, 0, 0, 0};
    SetServiceStatus(service_handle, &s);
}
static DWORD WINAPI service_ctrl(DWORD control, DWORD type, void *data, void *context) {
    (void)type, (void)data, (void)context;
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN) stopping = 1, service_state(SERVICE_STOP_PENDING, 0);
    return NO_ERROR;
}
static void WINAPI service_main(DWORD argc, char **argv) {
    char dir[MAX_PATH], log[MAX_PATH + 16];
    (void)argc, (void)argv;
    if (!(service_handle = RegisterServiceCtrlHandlerExA("", service_ctrl, NULL))) return;
    ExpandEnvironmentStringsA("%ProgramData%\\Xtrim", dir, sizeof dir);
    snprintf(log, sizeof log, "%s\\xtrim.log", dir);
    if (freopen(log, "a", stdout)) setvbuf(stdout, NULL, _IONBF, 0);
    if (freopen(log, "a", stderr)) setvbuf(stderr, NULL, _IONBF, 0);
    service_state(SERVICE_RUNNING, 0);
    service_state(SERVICE_STOPPED, (DWORD)service_body());
}
int win_service(int (*body)(void)) {
    SERVICE_TABLE_ENTRYA table[] = {{"", service_main}, {NULL, NULL}};
    service_body = body;
    return StartServiceCtrlDispatcherA(table) ? 0 : 1;
}
static int alive(void) { return WaitForSingleObject(engine, 0) == WAIT_TIMEOUT; }
static void cleanup(void) {
    while (route_count) DeleteIpForwardEntry2(&installed_routes[--route_count]);
    if (added_address.InterfaceLuid.Value) DeleteUnicastIpAddressEntry(&added_address);
    if (dns_guard) FwpmEngineClose0(dns_guard);
    if (!engine) return;
    CloseHandle(engine_input);
    if (WaitForSingleObject(engine, 10000) == WAIT_TIMEOUT) TerminateProcess(engine, 1);
}
// Address creation can return while Windows still checks for duplicates.
// Allow the configured DAD probes plus the existing gateway timeout.
static void wait_address(const char *ip) {
    MIB_UNICASTIPADDRESS_ROW row;
    InitializeUnicastIpAddressEntry(&row);
    row.InterfaceLuid = adapter;
    row.Address.si_family = AF_INET;
    CHECK(inet_pton(AF_INET, ip, &row.Address.Ipv4.sin_addr) == 1, "invalid local address");
    MIB_IPINTERFACE_ROW link = {.Family = AF_INET, .InterfaceLuid = adapter};
    CHECK(!GetIpInterfaceEntry(&link), "cannot inspect address timing");
    int64_t until = millis() + (int64_t)link.DadTransmits * link.RetransmitTime + 3000;
    do {
        CHECK(!GetUnicastIpAddressEntry(&row), "cannot inspect tunnel address");
        if (row.DadState == IpDadStatePreferred) return;
        CHECK(row.DadState == IpDadStateTentative, "tunnel address is unavailable");
        Sleep(50); // Same polling interval as the Mesh transport loop.
    } while (!stopping && millis() < until);
    CHECK(0, "tunnel address is still tentative");
}
#define ENGINE_PIPE "\\\\.\\pipe\\axis\\axis0"
static int request(const char *unused, const char *msg, const char *expected) {
    (void)unused;
    HANDLE h;
    while ((h = CreateFileA(ENGINE_PIPE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL)) == INVALID_HANDLE_VALUE)
        if (GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeA(ENGINE_PIPE, 1500)) return 0; // a status reader holds it
    static char reply[32768];
    DWORD n = 0, got;
    ULONG pid;
    int ok = 0;
    if (GetNamedPipeServerProcessId(h, &pid) && pid == GetProcessId(engine) && WriteFile(h, msg, (DWORD)strlen(msg), &got, NULL))
        while (!ok && n < sizeof reply - 1 && ReadFile(h, reply + n, sizeof reply - 1 - n, &got, NULL) && got) {
            n += got;
            reply[n] = 0;
            ok = engine_reply(reply, n, expected);
        }
    CloseHandle(h);
    return ok > 0;
}
static int find_adapter(const char *ip) { // the engine's interface holds our address
    MIB_UNICASTIPADDRESS_TABLE *table;
    struct in_addr want;
    int found = 0;
    if (inet_pton(AF_INET, ip, &want) != 1 || GetUnicastIpAddressTable(AF_INET, &table)) return 0;
    for (ULONG i = 0; i < table->NumEntries; i++)
        if (table->Table[i].Address.Ipv4.sin_addr.s_addr == want.s_addr) adapter = table->Table[i].InterfaceLuid, found++;
    FreeMibTable(table);
    return found == 1;
}
static void launch(const Card *self, const char *priv) {
    char path[MAX_PATH + 16], cmd[MAX_PATH + 32], profile[512], expected[96];
    DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
    CHECK(n && n < MAX_PATH, "cannot locate Xtrim");
    snprintf(cmd, sizeof cmd, "\"%s\" axis -f -", path);
    SECURITY_ATTRIBUTES sa = {.nLength = sizeof sa, .bInheritHandle = TRUE};
    HANDLE log = (HANDLE)_get_osfhandle(_fileno(stderr)), pass[2];
    CHECK(CreatePipe(&pass[0], &engine_input, &sa, 0) && SetHandleInformation(engine_input, HANDLE_FLAG_INHERIT, 0),
          "cannot prepare configuration pipe");
    pass[1] = log;
    int inherit = log != INVALID_HANDLE_VALUE && SetHandleInformation(log, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    // Pass exactly these handles: sockets are inheritable by default on Windows.
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    STARTUPINFOEXA si = {.StartupInfo = {.cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = pass[0],
                                         .hStdOutput = inherit ? log : NULL, .hStdError = inherit ? log : NULL},
                         .lpAttributeList = malloc(size)};
    PROCESS_INFORMATION pi;
    CHECK(si.lpAttributeList && InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size) &&
          UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, (1 + inherit) * sizeof *pass, NULL, NULL) &&
          CreateProcessA(path, cmd, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL, &si.StartupInfo, &pi),
          "cannot start the AXIS engine");
    DeleteProcThreadAttributeList(si.lpAttributeList);
    free(si.lpAttributeList);
    CloseHandle(pass[0]);
    CloseHandle(pi.hThread);
    engine = pi.hProcess;
    engine_profile(profile, sizeof profile, self, priv, 42100);
    CHECK(WriteFile(engine_input, profile, (DWORD)strlen(profile), &n, NULL), "cannot prepare tunnel");
    axis_wipe(profile, sizeof profile);
    snprintf(expected, sizeof expected, "local_public_key=%s\n", self->key);
    int found = 0; // a first start may install the Wintun driver, so wait as long as the engine runs
    while (!(found = request(device, "get=1\n\n", expected)) && alive() && !stopping) Sleep(50);
    NET_IFINDEX index;
    CHECK(found && find_adapter(self->ip) && !ConvertInterfaceLuidToIndex(&adapter, &index), "cannot start AXIS, run as administrator");
    wait_address(self->ip);
    MIB_IPINTERFACE_ROW row;
    InitializeIpInterfaceEntry(&row);
    row.Family = AF_INET;
    row.InterfaceLuid = adapter;
    CHECK(!GetIpInterfaceEntry(&row), "read mesh interface");
    row.NlMtu = MESH_MTU;
    row.SitePrefixLength = 0;
    CHECK(!SetIpInterfaceEntry(&row), "set mesh MTU");
    snprintf(device, sizeof device, "%lu", index);
    printf("Started %s at %s/32\n", device, self->ip);
}
static int insert_route(MIB_IPFORWARD_ROW2 *r) {
    if (route_count == sizeof installed_routes / sizeof *installed_routes || CreateIpForwardEntry2(r)) return 0;
    installed_routes[route_count++] = *r;
    return 1;
}
static int network_change(const char *operation, const char *cidr, int local) {
    char host[16];
    unsigned bits;
    SOCKADDR_INET ip = {.si_family = AF_INET};
    CHECK(sscanf(cidr, "%15[0-9.]/%u", host, &bits) == 2 && bits <= 32 &&
          inet_pton(AF_INET, host, &ip.Ipv4.sin_addr) == 1, "invalid IPv4 route");
    int add = !strcmp(operation, "add");
    if (local) {
        MIB_UNICASTIPADDRESS_ROW row;
        InitializeUnicastIpAddressEntry(&row);
        row.InterfaceLuid = adapter;
        row.Address = ip;
        row.OnLinkPrefixLength = bits;
        if (add ? CreateUnicastIpAddressEntry(&row) : DeleteUnicastIpAddressEntry(&row)) return 0;
        if (add) { added_address = row; wait_address(host); }
    } else if (add) {
        MIB_IPFORWARD_ROW2 row;
        InitializeIpForwardEntry(&row);
        row.InterfaceLuid = adapter;
        row.DestinationPrefix.Prefix = ip;
        row.DestinationPrefix.PrefixLength = bits;
        row.NextHop.si_family = AF_INET;
        row.Protocol = MIB_IPPROTO_NETMGMT;
        row.Metric = 0;
        return insert_route(&row);
    } else {
        for (size_t i = 0; i < route_count; i++) {
            MIB_IPFORWARD_ROW2 *r = installed_routes + i;
            if (r->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr != ip.Ipv4.sin_addr.s_addr ||
                r->DestinationPrefix.PrefixLength != bits) continue;
            int gone = !DeleteIpForwardEntry2(r);
            *r = installed_routes[--route_count];
            return gone;
        }
        return 0;
    }
    return 1;
}
static int system_tool(const char *name, const char *const args[]) {
    char path[MAX_PATH];
    UINT size = GetSystemDirectoryA(path, sizeof path);
    if (!size || size + strlen(name) + 2 > sizeof path) return -1;
    strcat(path, "\\");
    strcat(path, name);
    return (int)_spawnv(_P_WAIT, path, args);
}
static int dns_change(const char *ip) {
    char name[32], address[32];
    NET_IFINDEX index;
    if (ConvertInterfaceLuidToIndex(&adapter, &index) || strtoul(device, NULL, 10) != index) return -1;
    snprintf(name, sizeof name, "name=%s", device);
    snprintf(address, sizeof address, "address=%s", ip ? ip : "");
    return system_tool("netsh.exe", (const char *[]){"netsh", "interface", "ipv4", "set", "dnsservers",
                        name, ip ? "source=static" : "source=dhcp", ip ? address : NULL, "validate=no", NULL});
}
static void restore_dns(void) {
    if (dns_change(NULL)) fprintf(stderr, "Xtrim: check tunnel DNS\n");
}
static void exit_dns(const char *address, const char *iface) {
    // Never replace a custom static resolver on an existing driver adapter.
    GUID guid;
    WCHAR id[40], path[160], servers[2];
    DWORD size = sizeof servers;
    CHECK(!ConvertInterfaceLuidToGuid(&adapter, &guid) && StringFromGUID2(&guid, id, 40),
          "cannot identify DNS interface");
    swprintf(path, 160, L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\%ls", id);
    LONG rc = RegGetValueW(HKEY_LOCAL_MACHINE, path, L"NameServer", RRF_RT_REG_SZ, NULL, servers, &size);
    CHECK(rc == ERROR_FILE_NOT_FOUND || (!rc && !servers[0]), "tunnel DNS is already configured");
    CHECK(!dns_change(address), "cannot set tunnel DNS");
    atexit(restore_dns);
}
