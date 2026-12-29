// SPDX-License-Identifier: GPL-2.0-or-later
// Included before every file of the core in a build for Windows
// (tools/build_dosbox_pure.py): what the code NEO98 adds to the core takes
// from POSIX and the C library of Windows names differently. The files of
// that code stay as they are; a saved state of the other systems is named
// after their text (state_identity).
#pragma once
#ifdef _WIN32
#include <time.h>
static inline struct tm *localtime_r(const time_t *when, struct tm *out)
{
    return localtime_s(out, when) ? nullptr : out;
}
#endif
