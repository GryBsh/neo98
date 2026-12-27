// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include_next <sys/time.h>
#ifdef _WIN32
#include <time.h>
#include "stat.h"
#ifdef __cplusplus
static inline int utimes(const char *path, const struct timeval times[2])
{
    if (!times) return neo98_posix_utimens(path, nullptr);
    const struct timespec values[2] = {{times[0].tv_sec, times[0].tv_usec * 1000}, {times[1].tv_sec, times[1].tv_usec * 1000}};
    return neo98_posix_utimens(path, values);
}
#endif
#endif
