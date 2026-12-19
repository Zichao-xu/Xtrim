#include <iphlpapi.h>
#include <process.h>
#include <netioapi.h>
HANDLE win_launch(const Card *, const char *, const char *, NET_LUID *);
void win_stop(void);
int win_edit(const Card *, const char *, const char *, const uint8_t *);
static HANDLE engine;
static NET_LUID adapter;
static DWORD lan_index;
static MIB_UNICASTIPADDRESS_ROW added_address;
static char device[16];
static MIB_IPFORWARD_ROW2 installed_routes[2*SLOTS + 2];
static size_t route_count;
static BOOL WINAPI mesh_ctrl(DWORD type) {
    if (type == CTRL_BREAK_EVENT && options.watch) reload = 1;
    else stopping = 1;
    return TRUE;
}
// The background service (D017): the service manager's stop ends the run as Ctrl+C does, and the
// output goes to %ProgramData%\AXIS\axis.log.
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
    ExpandEnvironmentStringsA("%ProgramData%\\AXIS", dir, sizeof dir);
    CreateDirectoryA(dir, NULL);
    snprintf(log, sizeof log, "%s\\axis.log", dir);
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
    if (engine) win_stop();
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
static void launch(const Card *self, const char *priv) {
    engine = win_launch(self, priv, user_reason(), &adapter);
    NET_IFINDEX index;
    CHECK(engine && !ConvertInterfaceLuidToIndex(&adapter, &index), "cannot start AXIS, run as administrator");
    wait_address(self->ip);
    snprintf(device, sizeof device, "%lu", index);
    printf("Started %s at %s/32\n", device, self->ip);
}
static void configure_peer(const Card *c, int index, const char *endpoint, int reset, const char *cidr) {
    if (reset) CHECK(win_edit(c, "-", NULL, NULL), "cannot retire old peer session");
    if (cidr) CHECK(win_edit(c, endpoint, cidr, psk[index]), "cannot install signed peer");
}
static void insert_route(MIB_IPFORWARD_ROW2 *r) {
    CHECK(route_count < sizeof installed_routes / sizeof *installed_routes &&
          !CreateIpForwardEntry2(r), "cannot reserve peer route");
    installed_routes[route_count++] = *r;
}
static void network_change(const char *operation, const char *cidr, int local) {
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
        CHECK(!(add ? CreateUnicastIpAddressEntry(&row) : DeleteUnicastIpAddressEntry(&row)), "cannot change member IP");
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
        insert_route(&row);
    } else {
        for (size_t i = 0; i < route_count; i++) {
            MIB_IPFORWARD_ROW2 *r = installed_routes + i;
            if (r->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr != ip.Ipv4.sin_addr.s_addr ||
                r->DestinationPrefix.PrefixLength != bits) continue;
            CHECK(!DeleteIpForwardEntry2(r), "cannot remove peer route");
            *r = installed_routes[--route_count];
            return;
        }
        CHECK(0, "missing peer route");
    }
}
static void pin(const char *via) {
    SOCKADDR_INET ip = {.si_family = AF_INET}, src;
    MIB_IPFORWARD_ROW2 best;
    CHECK(inet_pton(AF_INET, via, &ip.Ipv4.sin_addr) == 1 &&
          !GetBestRoute2(NULL, 0, NULL, &ip, 0, &best, &src) &&
          best.InterfaceLuid.Value != adapter.Value, "cannot inspect endpoint route");
    if (best.DestinationPrefix.PrefixLength == 32 || !best.NextHop.Ipv4.sin_addr.s_addr) return;
    MIB_IPFORWARD_ROW2 row;
    InitializeIpForwardEntry(&row);
    row.InterfaceLuid = best.InterfaceLuid;
    row.DestinationPrefix.Prefix = ip;
    row.DestinationPrefix.PrefixLength = 32;
    row.NextHop = best.NextHop;
    row.Protocol = MIB_IPPROTO_NETMGMT;
    row.Metric = 0;
    insert_route(&row);
}
static int system_tool(const char *name, const char *const args[]) {
    char path[MAX_PATH];
    UINT size = GetSystemDirectoryA(path, sizeof path);
    if (!size || size + strlen(name) + 2 > sizeof path) return -1;
    strcat(path, "\\");
    strcat(path, name);
    return (int)_spawnv(_P_WAIT, path, args);
}
static int probe_gateway(const char *address) {
    return !system_tool("ping.exe", (const char *[]){"ping", "-n", "3", "-w", "1000", address, NULL});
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
    if (dns_change(NULL)) fprintf(stderr, "AXIS Mesh: check tunnel DNS\n");
}
static void exit_dns(const char *address, const char *iface) {
    CHECK(probe_dns(address, iface, 1), "exit DNS unavailable; upgrade the gateway first");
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
