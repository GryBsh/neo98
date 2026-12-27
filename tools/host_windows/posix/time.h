// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include_next <time.h>
#ifdef _WIN32
// struct timespec, nanosleep and clock_gettime of winpthreads.
#include <pthread_time.h>
#ifdef __cplusplus
#ifndef _POSIX_THREAD_SAFE_FUNCTIONS
static inline struct tm *localtime_r(const time_t *time, struct tm *out) { return localtime_s(out, time) ? nullptr : out; }
static inline struct tm *gmtime_r(const time_t *time, struct tm *out) { return gmtime_s(out, time) ? nullptr : out; }
#endif
static inline time_t timegm(struct tm *time) { return _mkgmtime(time); }
#endif
#endif
