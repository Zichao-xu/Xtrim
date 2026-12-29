// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// The AXIS engine, unchanged, inside xtrim: xtrim axis ... runs it as its own process.
#define main axis_main
#ifdef _WIN32
#include "../axis/core/tools/axis-win.c"
#else
#include "../axis/core/tools/axis.c"
#endif
