// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#ifndef AXIS_PACKET_FLOW
#ifndef _WIN32
#include <sys/file.h>
#endif
#include "exit_check.h"
#include "record.h"
#include <stddef.h>
#include "exit_metrics.h"

// A short-lived view for "mesh peers", also used by Mac state.
// The signed roster stays immutable. The publisher holds an exclusive
// lock for its lifetime. A stopped or crashed publisher has no live view.
typedef struct {
    uint8_t network[32], path[SLOTS], internet;
    char revision[21], selected[65];
    int8_t local_network;
    // Keep the unaligned legacy prefix byte-for-byte readable.
    uint8_t metrics[sizeof(ExitView)];
    Hostname hosts[SLOTS];
} LiveStatus;
static const char live_file[] = "live-status";

// A reader must find the publisher's exclusive lock. Acquiring a shared
// lock itself means that the record is stale. Never wait in either process.
static inline int live_lock(int fd, int publisher, size_t length) {
#ifdef _WIN32
    // Windows byte locks deny reads. Lock one byte beyond the record.
    OVERLAPPED at = {.Offset = (DWORD)length};
    DWORD flags = LOCKFILE_FAIL_IMMEDIATELY | (publisher ? LOCKFILE_EXCLUSIVE_LOCK : 0);
    BOOL held = LockFileEx((HANDLE)_get_osfhandle(fd), flags, 0, 1, 0, &at);
    return publisher ? held : (!held && GetLastError() == ERROR_LOCK_VIOLATION);
#else
    (void)length;
    int rc = flock(fd, (publisher ? LOCK_EX : LOCK_SH) | LOCK_NB);
    return publisher ? !rc : (rc < 0 && errno == EWOULDBLOCK);
#endif
}
static inline int open_live(void) {
    unlink(live_file);
#ifdef _WIN32
    // win_input verifies the private ACL and denies concurrent writes. Keep
    // a read handle for the lifetime lock, reopening for changed samples only.
    HANDLE h = CreateFileA(live_file, GENERIC_READ | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
                           NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    int fd = _open_osfhandle((intptr_t)h, _O_RDONLY | _O_BINARY);
    if (fd < 0) { CloseHandle(h); return -1; }
#else
    int fd = open(live_file, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
#endif
    if (fd >= 0 && !live_lock(fd, 1, sizeof(LiveStatus))) { close(fd); return -1; }
    return fd;
}
static inline int write_live(int fd, const LiveStatus *s) {
#ifdef _WIN32
    HANDLE out = ReOpenFile((HANDLE)_get_osfhandle(fd), GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_DELETE, 0);
    if (out == INVALID_HANDLE_VALUE) return 0;
    DWORD n;
    int ok = WriteFile(out, s, sizeof *s, &n, NULL) && n == sizeof *s;
    CloseHandle(out);
    return ok;
#else
    return pwrite(fd, s, sizeof *s, 0) == sizeof *s;
#endif
}
static inline int read_live(LiveStatus *s, const uint8_t *id, const Policy *p) {
    int fd = record_input(live_file, 1, 0);
    if (fd < 0) return 0;
    ssize_t n = read(fd, s, sizeof *s);
    ssize_t old = offsetof(LiveStatus,local_network);
    ssize_t unnamed = offsetof(LiveStatus,hosts);
    if (n < 0 || !live_lock(fd, 0, (size_t)n)) { close(fd); return 0; }
    if (n <= unnamed) memset(s->hosts,0,sizeof s->hosts);
    if (n == old) s->local_network = -1;
    // An unversioned v68 view carried its 648-byte score after this prefix.
    // Preserve connection fields during an upgrade, never its old grade.
    if (n == old+1+648) n=old+1;
    if (n == old || n == old+1) memset(s->metrics,0,sizeof s->metrics);
    int ok = (n == sizeof *s || n == unnamed || n == old || n == old+1) &&
        !memcmp(s->network, id, 32) && !memcmp(s->revision, p->version, sizeof s->revision) &&
        !s->selected[64];
    close(fd);
    return ok;
}
#endif
