#pragma once
static const char *mesh_home(void) {
#ifdef _WIN32
    // Machine-wide (D017): an administrator and the service, running as SYSTEM, share one home. A
    // home made earlier in the user's profile keeps working for that user until it is moved.
    static char path[MAX_PATH], old[MAX_PATH];
    const char *data = getenv("ProgramData"), *local = getenv("LOCALAPPDATA");
    if (!data || !*data || snprintf(path, sizeof path, "%s/AXIS-Mesh", data) >= MAX_PATH) {
        fprintf(stderr, "AXIS: invalid program data directory\n");
        exit(1);
    }
    if (access(path, 0) && local && *local && snprintf(old, sizeof old, "%s/AXIS-Mesh", local) < MAX_PATH && !access(old, 0))
        return old;
    return path;
#else
#ifdef __linux__
    if (!access("/usr/lib/axis-mesh/gateway", X_OK)) return "/etc/axis-mesh-pq";
#endif
    return "/var/lib/axis-mesh-pq";
#endif
}
