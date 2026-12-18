#pragma once
#include <stddef.h>
// macOS arm64 service API. A tag must fit the signed manifest.
typedef struct axis_updates axis_updates;
typedef struct {
    char current[4096], latest[4096], pending[4096];
    const char *state;
} axis_update_status;
typedef int (*axis_launch)(const char *version, const void *bytes, size_t len, void *context);
axis_updates *axis_updates_open(const char *private_dir, const char *version);
axis_update_status axis_updates_status(axis_updates *);
void axis_updates_check(axis_updates *);
// The callback returns zero on readiness. Stop failed children before returning.
// Do not reenter this manager from the callback.
int axis_updates_start(axis_updates *, const void *baseline, size_t len, axis_launch, void *context);
// Close after all callers have returned.
void axis_updates_close(axis_updates *);
