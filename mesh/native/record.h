// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Private home records. Optional hints tolerate I/O failures; identity and policy never do.
static inline int record_input(const char *path, int secret, int required) {
#ifdef _WIN32
    (void)required;
    return win_input(path, secret);
#else
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    struct stat st;
    int regular = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode);
    if (regular && (!secret || (st.st_uid == geteuid() && !(st.st_mode & 077)))) return fd;
    if (fd >= 0) close(fd);
    if (required) net_fail(regular ? "use a private key file (0600)" : "cannot open input file");
    return -1;
#endif
}

static inline int record_write(const char *name, const void *data, size_t size, int durable) {
    char tmp[] = ".record-XXXXXX";
#ifdef _WIN32
    int out = _mktemp_s(tmp, sizeof tmp) ? -1 : open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_BINARY, 0600);
#else
    int out = mkstemp(tmp);
#endif
    if (out < 0) return 0;
    int ok = write(out, data, size) == (ssize_t)size && (!durable || !fsync(out));
    if (close(out)) ok = 0;
#ifdef _WIN32
    if (ok && MoveFileExA(tmp, name, MOVEFILE_REPLACE_EXISTING | (durable ? MOVEFILE_WRITE_THROUGH : 0))) return 1;
#else
    if (ok && !rename(tmp, name)) return 1;
#endif
    unlink(tmp);
    return 0;
}
