// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifdef _WIN32
#include "../neo98_posix.h"
#define WNOHANG 1
#define WIFEXITED(status) (((status) & 0x7f000000) == 0)
#define WEXITSTATUS(status) ((status) & 0xff)
#define WIFSIGNALED(status) (((status) & 0x7f000000) != 0)
#define WTERMSIG(status) (((status) >> 24) & 0x7f)
#ifdef __cplusplus
extern "C" {
#endif
// A process of posix_process.cpp: its number is the one CreateProcess gave.
int neo98_posix_waitpid(int pid, int *status, int options);
#ifdef __cplusplus
}
static inline int waitpid(int pid, int *status, int options) { return neo98_posix_waitpid(pid, status, options); }
#endif
#endif
