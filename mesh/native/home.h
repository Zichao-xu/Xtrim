// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
static const char *mesh_home(void) {
#ifdef _WIN32
    // Machine-wide (D017): an administrator and the service, running as SYSTEM, share one home.
    static char path[MAX_PATH];
    const char *data = getenv("ProgramData");
    if (!data || !*data || snprintf(path, sizeof path, "%s/Xtrim", data) >= MAX_PATH) {
        fprintf(stderr, "Xtrim: invalid program data directory\n");
        exit(1);
    }
    return path;
#else
#ifdef __linux__
    if (!access("/usr/lib/xtrim/gateway", X_OK)) return "/etc/xtrim";
#endif
    return "/var/lib/xtrim";
#endif
}
