// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <fcntl.h>
#ifdef _WIN32
#include "../neo98_posix.h"
#define LOCK_SH 1
#define LOCK_EX 2
#define LOCK_NB 4
#define LOCK_UN 8
#ifdef __cplusplus
static inline int flock(int fd, int operation) { return neo98_posix_flock(fd, operation); }
#endif
#endif
