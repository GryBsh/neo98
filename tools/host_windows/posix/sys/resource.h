// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifdef _WIN32
#include <sys/time.h>
#define RLIMIT_NOFILE 7
#define RLIMIT_CORE 4
#define RLIMIT_STACK 3
#define RLIMIT_AS 9
#define RLIM_INFINITY (~0ull)
#define PRIO_PROCESS 0
typedef unsigned long long rlim_t;
struct rlimit { rlim_t rlim_cur, rlim_max; };
// The processor time of this process and its largest size in kilobytes,
// as Linux counts them.
#define RUSAGE_SELF 0
struct rusage { struct timeval ru_utime, ru_stime; long ru_maxrss; };
#ifdef __cplusplus
extern "C" {
#endif
int neo98_posix_getrlimit(int resource, struct rlimit *limit);
int neo98_posix_setrlimit(int resource, const struct rlimit *limit);
int neo98_posix_getrusage(long long *user_microseconds, long long *system_microseconds, long long *largest_kilobytes);
#ifdef __cplusplus
}
static inline int getrlimit(int resource, struct rlimit *limit) { return neo98_posix_getrlimit(resource, limit); }
static inline int setrlimit(int resource, const struct rlimit *limit) { return neo98_posix_setrlimit(resource, limit); }
static inline int setpriority(int, int, int) { return 0; }
static inline int getrusage(int, struct rusage *usage)
{
    long long user = 0, system = 0, largest = 0;
    if (neo98_posix_getrusage(&user, &system, &largest)) return -1;
    usage->ru_utime.tv_sec = (long)(user / 1000000); usage->ru_utime.tv_usec = (long)(user % 1000000);
    usage->ru_stime.tv_sec = (long)(system / 1000000); usage->ru_stime.tv_usec = (long)(system % 1000000);
    usage->ru_maxrss = (long)largest;
    return 0;
}
#endif
#endif
