#pragma once
static const char *mesh_home(void) {
#ifdef _WIN32
    static char path[MAX_PATH];
    const char *local = getenv("LOCALAPPDATA");
    if (!local || !*local || snprintf(path, sizeof path, "%s/AXIS-Mesh", local) >= MAX_PATH) {
        fprintf(stderr, "AXIS: invalid local application directory\n");
        exit(1);
    }
    return path;
#else
#ifdef __linux__
    if (!access("/usr/lib/axis-mesh/gateway", X_OK)) return "/etc/axis-mesh-pq";
#endif
    return "/var/lib/axis-mesh-pq";
#endif
}
