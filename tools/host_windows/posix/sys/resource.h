// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifdef _WIN32
#define RLIMIT_NOFILE 7
#define RLIMIT_CORE 4
#define RLIMIT_STACK 3
#define RLIMIT_AS 9
#define RLIM_INFINITY (~0ull)
#define PRIO_PROCESS 0
typedef unsigned long long rlim_t;
struct rlimit { rlim_t rlim_cur, rlim_max; };
#ifdef __cplusplus
extern "C" {
#endif
int neo98_posix_getrlimit(int resource, struct rlimit *limit);
int neo98_posix_setrlimit(int resource, const struct rlimit *limit);
#ifdef __cplusplus
}
static inline int getrlimit(int resource, struct rlimit *limit) { return neo98_posix_getrlimit(resource, limit); }
static inline int setrlimit(int resource, const struct rlimit *limit) { return neo98_posix_setrlimit(resource, limit); }
static inline int setpriority(int, int, int) { return 0; }
#endif
#endif
